#!/usr/bin/env python3
"""Safely cherry-pick commits from cnb/main onto sanitized origin/main with leak guards."""

import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FORBIDDEN_PATHS = {
    ".cnb.yml",
    "deps/submodules/minirtc-patches/52491b-macos-signaling-ca.patch",
}
# Store SHA-256 digests of private host/pin tokens so this public script never discloses them.
FORBIDDEN_TOKEN_SHA256 = {
    "406560d9d1c74af3f221bcd19959a38aa3fa2b688e282acea7180d560c95cd43",
    "5d321755f15708372dead9cda4923249f2ae3a31a31e28eec268046b7667c3f0",
}
PEM_MARK = "-----" + "BEGIN"
FORBIDDEN_SUBSTRINGS = (
    f"{PEM_MARK} PRIVATE KEY-----",
    f"{PEM_MARK} EC PRIVATE KEY-----",
    f"{PEM_MARK} RSA PRIVATE KEY-----",
    f"{PEM_MARK} OPENSSH PRIVATE KEY-----",
)
TOKEN_RE = re.compile(r"(?:\d{1,3}\.){3}\d{1,3}|[0-9a-fA-F]{64}")


def git(*args, cwd=ROOT):
    return subprocess.check_output(["git", "-C", str(cwd), *args], text=True).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("commits", nargs="+", help="Commit SHAs or ranges to cherry-pick onto origin/main")
    parser.add_argument("--tag", help="Optional tag (e.g. v3.8.5) to update on origin after verification")
    parser.add_argument("--dry-run", action="store_true", help="Verify cherry-pick and leak scan without pushing")
    args = parser.parse_args()

    commit_list = [c for c in git("rev-list", "--reverse", *args.commits).splitlines() if c]
    if not commit_list:
        raise RuntimeError("No commits resolved to cherry-pick")

    git("fetch", "origin", "main:refs/remotes/origin/main")
    wt = Path(tempfile.mkdtemp(prefix="yundesk-public-sync-"))
    try:
        git("worktree", "add", "--detach", str(wt), "origin/main")
        for sha in commit_list:
            proc = subprocess.run(["git", "-C", str(wt), "cherry-pick", sha])
            if proc.returncode != 0:
                unmerged = set(git("diff", "--name-only", "--diff-filter=U", cwd=wt).splitlines())
                if unmerged and unmerged <= FORBIDDEN_PATHS:
                    subprocess.check_call(["git", "-C", str(wt), "rm", "-f", "--ignore-unmatch", *sorted(unmerged)])
                    staged = git("diff", "--cached", "--name-only", cwd=wt).splitlines()
                    if staged:
                        subprocess.check_call(["git", "-C", str(wt), "cherry-pick", "--continue"],
                                              env={**subprocess.os.environ, "GIT_EDITOR": "true"})
                    else:
                        subprocess.check_call(["git", "-C", str(wt), "cherry-pick", "--skip"])
                else:
                    raise RuntimeError(f"Cherry-pick conflict on {sha}: {sorted(unmerged)}")
        subprocess.check_call([sys.executable, str(wt / "scripts/version.py"), "check"], cwd=wt)

        changed_files = set(git("diff", "--name-only", "origin/main..HEAD", cwd=wt).splitlines())
        leaked_paths = sorted(changed_files & FORBIDDEN_PATHS)
        if leaked_paths:
            raise RuntimeError(f"Blocked public push: private paths modified: {leaked_paths}")

        added_lines = [
            line[1:]
            for line in git("diff", "-U0", "origin/main..HEAD", cwd=wt).splitlines()
            if line.startswith("+") and not line.startswith("+++")
        ]
        joined = "\n".join(added_lines)
        for sub in FORBIDDEN_SUBSTRINGS:
            if sub in joined:
                raise RuntimeError(f"Blocked public push: forbidden key material detected: {sub!r}")
        for match in TOKEN_RE.findall(joined):
            digest = hashlib.sha256(match.lower().encode("ascii")).hexdigest()
            if digest in FORBIDDEN_TOKEN_SHA256:
                raise RuntimeError("Blocked public push: forbidden private host/pin token detected")

        head_sha = git("rev-parse", "HEAD", cwd=wt)
        if args.dry_run:
            print(f"Dry-run passed: sanitized commit {head_sha} ({len(changed_files)} files)")
            return

        subprocess.check_call(["git", "-C", str(wt), "push", "origin", "HEAD:refs/heads/main"])
        if args.tag:
            subprocess.check_call(["git", "-C", str(wt), "push", "--force", "origin", f"HEAD:refs/tags/{args.tag}"])
        git("fetch", "origin", "main:refs/remotes/origin/main")
        print(f"Pushed sanitized commit {head_sha} to origin/main" + (f" and tag {args.tag}" if args.tag else ""))
    finally:
        subprocess.run(["git", "-C", str(ROOT), "worktree", "remove", "--force", str(wt)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        shutil.rmtree(wt, ignore_errors=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"sync_public: {exc}", file=sys.stderr)
        sys.exit(1)
