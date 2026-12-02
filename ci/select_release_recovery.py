"""Select a tested tag artifact for completing the advertised GitHub release."""

import os
from pathlib import Path
import subprocess
import sys
from urllib.parse import urlencode

from debian_release import (
    GitHub, MANIFEST, ReleaseError, SHA256, SOURCE_MARKER, check_marker,
    existing_asset, fail_unless, load_marker, matches,
)

BUILD_WORKFLOW = "build.yml"
STAGE_JOB = "validate complete Debian release artifacts"
ARTIFACT = "onboard-cpp-debian-release"


def tested_artifact(api, tag, commit):
    actions = f"{api.prefix}/actions"
    query = urlencode({"branch": tag, "event": "push", "head_sha": commit,
                       "status": "completed", "per_page": 100})
    runs = api.get(f"{actions}/workflows/{BUILD_WORKFLOW}/runs?{query}")["workflow_runs"]
    for run in runs:
        if (run.get("event") != "push" or run.get("head_branch") != tag
                or run.get("head_sha") != commit or run.get("status") != "completed"
                or (run.get("head_repository") or {}).get("full_name") != api.repository):
            continue
        run_id = run["id"]
        fail_unless(type(run_id) is int and run_id > 0, "Invalid GitHub workflow run ID")
        jobs = api.get(f"{actions}/runs/{run_id}/jobs?filter=all&per_page=100")["jobs"]
        if not any(job["name"] == STAGE_JOB and job["conclusion"] == "success" for job in jobs):
            continue
        artifacts = api.get(f"{actions}/runs/{run_id}/artifacts?name={ARTIFACT}")["artifacts"]
        candidates = [item for item in artifacts if item["name"] == ARTIFACT and not item["expired"]]
        if not candidates:
            continue
        fail_unless(len(candidates) == 1, f"Ambiguous staged assets for workflow run {run_id}")
        artifact = candidates[0]
        artifact_id = artifact["id"]
        digest = artifact.get("digest")
        fail_unless(type(artifact_id) is int and artifact_id > 0
                    and isinstance(digest, str) and digest.startswith("sha256:")
                    and matches(SHA256, digest[7:]),
                    f"Missing or invalid metadata for the staged artifact in workflow run {run_id}")
        return run_id, artifact_id
    return None


def select_recovery(api, tag, commit):
    release = api.find_release(tag)
    if not release or release["draft"] or release["prerelease"]:
        print(f"No stable public release to complete for {tag}", file=sys.stderr)
        return None
    release_id = release["id"]
    fail_unless(type(release_id) is int and release_id > 0, "Invalid GitHub release ID")
    manifest = existing_asset(api.assets(release_id), MANIFEST)
    if manifest and manifest["state"] != "starter":
        print(f"Release {tag} already has its package manifest", file=sys.stderr)
        return None
    fail_unless(not release.get("immutable"), f"GitHub release {tag} is immutable")
    api.verify_tag(tag, commit)
    selected = tested_artifact(api, tag, commit)
    if selected is None:
        print(f"No verified package stage is available for {tag}", file=sys.stderr)
        return None
    run_id, artifact_id = selected
    return {"tag": tag, "commit": commit, "release_id": release_id,
            "run_id": run_id, "artifact_id": artifact_id}


def run():
    marker = load_marker(SOURCE_MARKER)
    repository = f"https://github.com/{os.environ['GITHUB_REPOSITORY']}"
    check_marker(marker, repository)
    tag = marker["release_tag"]
    tag_ref = f"refs/tags/{tag}^{{commit}}"
    tagged = subprocess.run(["git", "rev-parse", "--verify", "--quiet", tag_ref],
                            capture_output=True, text=True, timeout=15)
    if tagged.returncode != 0:
        print(f"The advertised release tag {tag} does not exist yet", file=sys.stderr)
        return
    commit = tagged.stdout.strip()
    subprocess.run(["git", "merge-base", "--is-ancestor", commit, "HEAD"], check=True, timeout=15)
    api = GitHub(repository, os.environ["GH_TOKEN"])
    result = select_recovery(api, tag, commit)
    if result:
        with Path(os.environ["GITHUB_OUTPUT"]).open("a", encoding="utf-8") as outputs:
            for key, value in result.items():
                print(f"{key}={value}", file=outputs)


if __name__ == "__main__":
    try:
        run()
    except (ReleaseError, OSError, ValueError, subprocess.SubprocessError) as error:
        sys.exit(f"debian release recovery: {error}")
