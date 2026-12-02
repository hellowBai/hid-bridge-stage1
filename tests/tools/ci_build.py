#!/usr/bin/env python3
"""Push the board-test firmware, trigger the cloud build, and retry on failure.

Unlike publish_and_build.py this one survives a failed build: it sleeps
--interval seconds (default 15 min) and tries again, up to --retry times, so
nobody has to wake a session up to re-kick the build.

Usage:
    python3 测试/tools/ci_build.py                 # push + build, retry 4x15min
    python3 测试/tools/ci_build.py --retry 6 --interval 600
    python3 测试/tools/ci_build.py --no-push       # only dispatch on current HEAD

Exit code 0 = artifact downloaded into 测试/build/.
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
SRC_TOOLS = os.path.join(ROOT, "测试", "tools")
SRC_README = os.path.join(ROOT, "测试", "README.md")
REPO = os.path.join(ROOT, "中间产物", "cloud-build-repo")
REPO_FW = REPO  # project root: src/, lib/, boards/, platformio.ini
REPO_TOOLS = os.path.join(REPO, "tests", "tools")
REPO_README = os.path.join(REPO, "tests", "README.md")
REPO_WF = os.path.join(REPO, ".github", "workflows", "build.yml")
OUT = os.path.join(ROOT, "测试", "build")
LOG_DIR = os.path.join(ROOT, "测试", "logs")
TOKEN_FILE = os.path.expanduser("~/.workbuddy/secrets/github-token.json")
OWNER_REPO = "hellowBai/hid-bridge-stage1"
WORKFLOW = "build.yml"
ARTIFACT = "boardtest-firmware"


def ts():
    return time.strftime("%H:%M:%S")


def log(msg):
    print("[%s] %s" % (ts(), msg), flush=True)


def token():
    with open(TOKEN_FILE) as f:
        return json.load(f)["token"]


def sh(cmd, cwd=None, check=True):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if check and r.returncode != 0:
        raise SystemExit("FAILED: %s\n%s\n%s" % (" ".join(cmd), r.stdout, r.stderr))
    return r.stdout.strip()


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
    # The manual and the host-side client belong in the repo as well: without
    # them a fresh clone can build the firmware but has no idea how to flash or
    # drive it. They were copied by hand once and immediately drifted, so they
    # are mirrored here.
    if os.path.isdir(REPO_TOOLS):
        shutil.rmtree(REPO_TOOLS)
    shutil.copytree(SRC_TOOLS, REPO_TOOLS,
                    ignore=shutil.ignore_patterns("__pycache__", "*.pyc",
                                                  ".DS_Store", "btpair"))
    shutil.copy2(SRC_README, REPO_README)
    os.makedirs(os.path.dirname(REPO_WF), exist_ok=True)
    shutil.copy2(SRC_WF, REPO_WF)


def commit_push(msg):
    # lib/ and boards/ are shared with the Stage1 build and are edited in place
    # here; forgetting to stage them silently rebuilds the previous revision,
    # which is how a "fix" once came back with the same head_sha.
    sh(["git", "add", "-A", "src", "platformio.ini", "partitions_test.csv", "tests", ".github", "lib", "boards"], cwd=REPO)
    if subprocess.run(["git", "diff", "--cached", "--quiet"], cwd=REPO).returncode != 0:
        sh(["git", "-c", "user.name=allen",
            "-c", "user.email=hellowBai@users.noreply.github.com",
            "commit", "-q", "-m", msg], cwd=REPO)
        log("committed " + sh(["git", "log", "--oneline", "-1"], cwd=REPO))
    sh(["git", "push", "origin", "main"], cwd=REPO)
    return sh(["git", "rev-parse", "HEAD"], cwd=REPO)


def dispatch():
    """Kick the workflow even when no files changed (e.g. lib-only retry)."""
    t0 = time.time()
    sh(["curl", "-sS", "-X", "POST",
        "-H", "Authorization: Bearer " + token(),
        "-H", "Accept: application/vnd.github+json",
        "https://api.github.com/repos/%s/actions/workflows/%s/dispatches"
        % (OWNER_REPO, WORKFLOW),
        "-d", '{"ref":"main"}'])
    log("workflow_dispatch sent")
    return t0


def wait_run(since, timeout=1500):
    """Wait for the run created at/after `since`, return (id, conclusion, sha)."""
    log("waiting for a run started after %s ..." % time.strftime("%H:%M:%S", time.localtime(since)))
    t0 = time.time()
    seen = None
    while time.time() - t0 < timeout:
        runs = api("/repos/%s/actions/runs?per_page=10" % OWNER_REPO).get("workflow_runs", [])
        for r in runs:
            if not r["path"].endswith(WORKFLOW):
                continue
            created = time.mktime(time.strptime(r["created_at"], "%Y-%m-%dT%H:%M:%SZ")) - time.timezone
            if created + 5 < since:
                continue
            seen = r["id"]
            if r["status"] == "completed":
                log("run %s -> %s (%s)" % (r["id"], r["conclusion"], r["head_sha"][:8]))
                return r["id"], r["conclusion"], r["head_sha"]
            log("run %s still %s" % (r["id"], r["status"]))
            break
        time.sleep(15)
    raise SystemExit("timed out waiting for build (last run_id=%s)" % seen)


def tail_logs(run_id):
    """Print the compiler errors from a failed run so a retry is diagnosable.

    GitHub serves run logs as a zip; reading it as text yields binary noise,
    which is how two failures in a row got retried blind.
    """
    os.makedirs(LOG_DIR, exist_ok=True)
    path = os.path.join(LOG_DIR, "ci-fail-%s.log" % run_id)
    subprocess.run(["curl", "-sSL", "-H", "Authorization: Bearer " + token(),
                    "-o", path,
                    "https://api.github.com/repos/%s/actions/runs/%s/logs" % (OWNER_REPO, run_id)])
    if not os.path.exists(path) or os.path.getsize(path) == 0:
        log("no logs downloadable yet for run %s" % run_id)
        return

    hits = []
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            for name in z.namelist():
                txt = z.read(name).decode("utf-8", "replace")
                hits += [l for l in txt.splitlines()
                         if "error:" in l or "undefined reference" in l]
    else:
        txt = open(path, "rb").read().decode("utf-8", "replace")
        hits = [l for l in txt.splitlines() if "error" in l.lower()]

    log("failure excerpt (%s):" % os.path.relpath(path, ROOT))
    for l in hits[-25:]:
        print("    " + l.split("Z ", 1)[-1][:220])


def download(run_id):
    arts = api("/repos/%s/actions/runs/%s/artifacts" % (OWNER_REPO, run_id)).get("artifacts", [])
    art = next((a for a in arts if a["name"] == ARTIFACT), None)
    if not art:
        raise SystemExit("artifact %s not found in run %s" % (ARTIFACT, run_id))
    os.makedirs(OUT, exist_ok=True)
    zpath = os.path.join(OUT, ARTIFACT + ".zip")

    # The artifact endpoint 302-redirects to blob storage and the transfer does
    # occasionally stop early. A truncated zip used to surface as an uncaught
    # BadZipFile *after* the build had already succeeded, so the log ended on
    # "-> success" with no firmware and no explanation. Verify and retry here.
    url = ("https://api.github.com/repos/%s/actions/artifacts/%s/zip"
           % (OWNER_REPO, art["id"]))
    for attempt in range(1, 4):
        if os.path.exists(zpath):
            os.remove(zpath)
        sh(["curl", "-sSL", "--retry", "5", "--retry-delay", "2", "--retry-all-errors",
            "-H", "Authorization: Bearer " + token(),
            "-H", "Accept: application/vnd.github+json",
            "-o", zpath, url])
        size = os.path.getsize(zpath) if os.path.exists(zpath) else 0
        if size and zipfile.is_zipfile(zpath):
            break
        log("artifact download truncated (%d B, attempt %d/3), retrying" % (size, attempt))
        time.sleep(3)
    else:
        raise SystemExit("artifact %s could not be downloaded intact" % art["id"])

    with zipfile.ZipFile(zpath) as z:
        z.extractall(OUT)
    os.remove(zpath)
    log("downloaded -> %s" % OUT)
    for n in sorted(os.listdir(OUT)):
        p = os.path.join(OUT, n)
        if os.path.isfile(p):
            print("    %-26s %9d B" % (n, os.path.getsize(p)))


def main():
    args = sys.argv[1:]
    retry = int(args[args.index("--retry") + 1]) if "--retry" in args else 4
    interval = int(args[args.index("--interval") + 1]) if "--interval" in args else 900
    msg = args[args.index("--msg") + 1] if "--msg" in args else "test: board test firmware"

    for attempt in range(1, retry + 1):
        log("=== attempt %d/%d ===" % (attempt, retry))
        if "--no-push" not in args:
            sync()
            commit_push(msg)
        run_id, conclusion, sha = wait_run(dispatch())
        if conclusion == "success":
            download(run_id)
            log("BUILD OK sha=%s run=%s" % (sha[:8], run_id))
            return
        tail_logs(run_id)
        if attempt < retry:
            log("build %s — sleeping %ds before retry" % (conclusion, interval))
            time.sleep(interval)
    raise SystemExit("all %d attempts failed" % retry)


if __name__ == "__main__":
    main()
