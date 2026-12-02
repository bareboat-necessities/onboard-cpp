#!/usr/bin/env python3
"""Stage and publish complete Debian package releases without replacing assets."""

import argparse
from collections import defaultdict
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.error import HTTPError, URLError
from urllib.parse import quote, urlencode, urlsplit
from urllib.request import HTTPRedirectHandler, Request, build_opener

SUITES = ("bookworm", "trixie")
ARCHITECTURES = frozenset(("amd64", "arm64", "armhf"))
MANIFEST = "debian-packages.json"
SOURCE_MARKER = Path(__file__).resolve().parent.parent / "embarcos-pkg.json"
CHECKSUMS = "SHA256SUMS"
MAX_ASSETS = 1000
MAX_ASSET_SIZE = 2**31 - 1
MAX_METADATA_SIZE = 2**21
MAX_ATTEMPTS = 4
LEGACY_LABEL_PREFIX = "debian-release:"
REPOSITORY = re.compile(
    r"https://github\.com/[A-Za-z0-9](?:[A-Za-z0-9-]{0,37}[A-Za-z0-9])?/[A-Za-z0-9_.-]{1,100}"
)
ASSET_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._+~-]{0,199}", re.ASCII)
DEB_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._+-]*\.deb", re.ASCII)
PACKAGE_NAME = re.compile(r"[a-z0-9][a-z0-9+.-]+", re.ASCII)
VERSION = re.compile(r"[0-9A-Za-z.+:~-]+", re.ASCII)
GIT_OBJECT_ID = re.compile(r"(?:[0-9a-f]{40}|[0-9a-f]{64})", re.ASCII)
SHA256 = re.compile(r"[0-9a-f]{64}", re.ASCII)
MANIFEST_KEYS = {"schema", "repository", "tag", "source_commit", "packages"}
MARKER_TEXT_FIELDS = ("url", "release_tag", "name", "description")
MARKER_KEYS = {"schema_version", *MARKER_TEXT_FIELDS}
PACKAGE_KEYS = {"asset", "suite", "package", "version", "architecture", "size", "sha256"}


class ReleaseError(RuntimeError):
    """Report a validation or publication failure."""


class GitHubError(ReleaseError):
    def __init__(self, message, status=None, retry_delay=None):
        super().__init__(message)
        self.status = status
        self.retry_delay = retry_delay


def fail_unless(condition, message):
    if not condition:
        raise ReleaseError(message)


def matches(pattern, value):
    return isinstance(value, str) and pattern.fullmatch(value) is not None


def validate_name(name, package=False):
    pattern = DEB_NAME if package else ASSET_NAME
    fail_unless(matches(pattern, name) and len(name) <= 200 and not name.endswith("."),
                f"Unsafe release asset name: {name!r}")


def validate_repository(repository):
    fail_unless(matches(REPOSITORY, repository)
                and repository.rsplit("/", 1)[1] not in (".", "..")
                and not repository.lower().endswith(".git"),
                f"Expected a canonical GitHub repository URL, got {repository!r}")


def validate_tag(tag):
    fail_unless(isinstance(tag, str) and 1 <= len(tag) <= 255
                and all(ord(c) > 32 and ord(c) != 127 for c in tag),
                f"Invalid release tag: {tag!r}")
    result = subprocess.run(["git", "check-ref-format", f"refs/tags/{tag}"], timeout=15,
                            capture_output=True)
    fail_unless(result.returncode == 0, f"Invalid Git tag: {tag!r}")


def validate_coordinates(repository, tag, commit):
    validate_repository(repository)
    validate_tag(tag)
    fail_unless(matches(GIT_OBJECT_ID, commit), f"Expected full source commit SHA, got {commit!r}")


def binary_metadata(path, suite, name):
    validate_name(name, package=True)
    control = subprocess.run(
        ["dpkg-deb", "--show", "--showformat=${Package}\\n${Version}\\n${Architecture}\\n", "--", str(path)],
        capture_output=True, text=True, check=True, timeout=120,
    ).stdout.splitlines()
    fail_unless(len(control) == 3, f"Missing Debian control fields in {path.name}")
    package, version, arch = control
    return {
        "asset": name, "suite": suite, "package": package, "version": version,
        "architecture": arch, "size": path.stat().st_size, "sha256": file_sha256(path),
    }


def load_marker(path):
    marker = json.loads(path.read_bytes(), object_pairs_hook=json_pairs)
    fail_unless(isinstance(marker, dict) and marker.keys() == MARKER_KEYS,
                f"Invalid package marker fields in {path}")
    version = marker["schema_version"]
    fail_unless(type(version) is int and version == 1,
                "Expected package marker schema_version to be the integer 1")
    for field in MARKER_TEXT_FIELDS:
        value = marker[field]
        fail_unless(isinstance(value, str) and value and value == value.strip(),
                    f"Expected a nonempty string for package marker {field}")
    validate_repository(marker["url"])
    validate_tag(marker["release_tag"])
    return marker


def check_marker(marker, repository, tag=None):
    fail_unless(repository == marker["url"], "Release repository disagrees with embarcos-pkg.json url")
    if tag is not None:
        fail_unless(tag == marker["release_tag"], "Release tag disagrees with embarcos-pkg.json release_tag")


def validate_manifest(manifest, required=()):
    fail_unless(isinstance(manifest, dict) and manifest.keys() == MANIFEST_KEYS,
                "Invalid manifest fields")
    fail_unless(type(manifest["schema"]) is int and manifest["schema"] == 1,
                "Unsupported manifest schema")
    validate_coordinates(manifest["repository"], manifest["tag"], manifest["source_commit"])
    entries = manifest["packages"]
    fail_unless(isinstance(entries, list) and 1 <= len(entries) <= MAX_ASSETS - 2,
                "Invalid manifest package count")
    asset_names = set()
    by_target = defaultdict(dict)
    versions_checked = set()
    for entry in entries:
        fail_unless(isinstance(entry, dict) and entry.keys() == PACKAGE_KEYS,
                    "Invalid manifest package fields")
        asset, suite, package, version, arch = (entry[key] for key in
                                                ("asset", "suite", "package", "version", "architecture"))
        validate_name(asset, package=True)
        fail_unless(matches(PACKAGE_NAME, package) and not package.endswith("-dbgsym"),
                    f"Invalid distribution package: {package!r}")
        fail_unless(isinstance(suite, str) and suite in SUITES, f"Unsupported suite: {suite!r}")
        fail_unless(isinstance(arch, str) and arch in ARCHITECTURES | {"all"},
                    f"Unsupported architecture: {arch!r}")
        fail_unless(matches(VERSION, version), f"Invalid Debian version: {version!r}")
        if version not in versions_checked:
            result = subprocess.run(["dpkg", "--validate-version", version], timeout=15,
                                    capture_output=True)
            fail_unless(result.returncode == 0, f"Invalid Debian version: {version!r}")
            versions_checked.add(version)
        fail_unless(type(entry["size"]) is int and 1 <= entry["size"] <= MAX_ASSET_SIZE
                    and matches(SHA256, entry["sha256"]), f"Invalid size or SHA-256 for {asset}")
        fail_unless(asset.lower() not in asset_names, f"Duplicate manifest filename: {asset}")
        asset_names.add(asset.lower())
        versions = by_target[suite, package]
        fail_unless(arch not in versions, f"Duplicate target for {suite}/{package}/{arch}")
        versions[arch] = version
    packages = {package for _, package in by_target}
    missing = set(required) - packages
    fail_unless(not missing, f"Required distribution packages absent: {', '.join(sorted(missing))}")
    for package in sorted(packages):
        for suite in SUITES:
            versions = by_target[suite, package]
            fail_unless(versions.keys() in (ARCHITECTURES, {"all"}),
                        f"Incomplete target coverage for {suite}/{package}: {sorted(versions)}")
            fail_unless(len(set(versions.values())) == 1,
                        f"Architecture builds disagree on the Debian version for {suite}/{package}")


def file_sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def json_pairs(pairs):
    result = {}
    for key, value in pairs:
        fail_unless(key not in result, f"Duplicate JSON field: {key!r}")
        result[key] = value
    return result


def manifest_bytes(manifest):
    return (json.dumps(manifest, sort_keys=True, indent=2, ensure_ascii=True) + "\n").encode()


def checksum_bytes(digests):
    return "".join(f"{digest}  {name}\n" for name, digest in sorted(digests.items())).encode()


def verified_files(directory):
    files = {}
    folded_names = set()
    for path in directory.iterdir():
        validate_name(path.name)
        fail_unless(path.is_file() and not path.is_symlink(),
                    f"Expected a regular file in release staging: {path.name}")
        fail_unless(path.name.lower() not in folded_names, f"Duplicate release filename: {path.name}")
        fail_unless(1 <= path.stat().st_size <= MAX_ASSET_SIZE, f"Invalid release asset size: {path.name}")
        folded_names.add(path.name.lower())
        files[path.name] = path
    fail_unless(len(files) <= MAX_ASSETS, f"GitHub release asset limit is {MAX_ASSETS}")
    return files


def verify(directory, required=()):
    files = verified_files(directory)
    fail_unless({MANIFEST, CHECKSUMS} <= files.keys(), "Missing staged manifest or checksums")
    fail_unless(all(files[name].stat().st_size <= MAX_METADATA_SIZE for name in (MANIFEST, CHECKSUMS)),
                "Staged manifest or checksum list exceeds size limit")
    manifest = json.loads(files[MANIFEST].read_bytes(), object_pairs_hook=json_pairs)
    validate_manifest(manifest, required)
    digests = {name: file_sha256(path) for name, path in files.items() if name != CHECKSUMS}
    fail_unless(files[CHECKSUMS].read_bytes() == checksum_bytes(digests), "Staged SHA256SUMS does not match files")
    distributed = {entry["asset"] for entry in manifest["packages"]}
    for entry in manifest["packages"]:
        name = entry["asset"]
        fail_unless(name in files, f"Staged binary missing: {name}")
        actual = binary_metadata(files[name], entry["suite"], name)
        fail_unless(actual == entry, f"Staged binary metadata differs from manifest: {name}")
    for name, path in files.items():
        if name.endswith(".deb") and name not in distributed:
            actual = binary_metadata(path, SUITES[0], name)
            fail_unless(actual["package"].endswith("-dbgsym"),
                        f"Staged binary missing from manifest: {name}")
    return manifest, files, digests


def collect_sources(suite_dirs, supporting):
    roots = {}
    for item in suite_dirs:
        suite, separator, directory = item.partition("=")
        fail_unless(separator and directory and suite in SUITES and suite not in roots,
                    f"Expected one --suite-dir {item.split('=', 1)[0]}=PATH for a supported suite")
        roots[suite] = Path(directory)
    fail_unless(roots.keys() == set(SUITES), f"Required suite directories: {', '.join(SUITES)}")
    inputs = []
    for suite, root in roots.items():
        fail_unless(root.is_dir(), f"Missing build artifact directory: {root}")
        inputs.extend((path, suite) for path in sorted(root.rglob("*"))
                      if path.suffix in {".deb", ".ddeb"})
    return inputs + [(path, None) for path in supporting]


def stage(args, marker=None, *, tagged=False):
    repository = args.repository
    if not repository.startswith("https://"):
        repository = f"https://github.com/{repository}"
    validate_coordinates(repository, args.tag, args.source_commit)
    if marker is not None:
        check_marker(marker, repository, args.tag if tagged else None)
    inputs = collect_sources(args.suite_dir, args.asset)
    fail_unless(not args.output.exists(), f"Staging directory already exists: {args.output}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as temporary:
        work = Path(temporary) / "staged"
        work.mkdir()
        staged, packages = {}, []
        for path, suite in inputs:
            # Snapshot versions may have a tilde. Keep package bytes and their
            # internal Version, but use a safe distribution filename.
            name = path.name.replace("~", "-") if path.suffix == ".deb" else path.name
            validate_name(name)
            fail_unless(name.lower() not in {MANIFEST.lower(), CHECKSUMS.lower()},
                        f"Reserved release filename: {name}")
            fail_unless(path.is_file() and not path.is_symlink()
                        and 1 <= path.stat().st_size <= MAX_ASSET_SIZE,
                        f"Expected a regular, nonempty build artifact within the release size limit: {path}")
            if name.lower() in staged:
                # Source artifacts may repeat across architecture matrix downloads.
                old_name, old_suite = staged[name.lower()]
                fail_unless(name == old_name and suite == old_suite
                            and file_sha256(path) == file_sha256(work / old_name),
                            f"Conflicting build artifacts named {name}")
                continue
            copied = work / name
            shutil.copyfile(path, copied)
            staged[name.lower()] = (name, suite)
            if suite is not None and name.endswith(".deb"):
                entry = binary_metadata(copied, suite, name)
                if not entry["package"].endswith("-dbgsym"):
                    packages.append(entry)
        manifest = {"schema": 1, "repository": repository, "tag": args.tag,
                    "source_commit": args.source_commit, "packages": sorted(packages, key=lambda x: x["asset"])}
        validate_manifest(manifest, args.require_package)
        (work / MANIFEST).write_bytes(manifest_bytes(manifest))
        files = verified_files(work)
        (work / CHECKSUMS).write_bytes(checksum_bytes(
            {name: file_sha256(path) for name, path in files.items()}))
        verify(work, args.require_package)
        work.rename(args.output)
    print(f"Staged and verified {len(packages)} distribution packages for {args.tag}")


class GitHubAssetRedirect(HTTPRedirectHandler):
    def redirect_request(self, request, fp, code, message, headers, url):
        destination = urlsplit(url)
        allowed_hosts = {"release-assets.githubusercontent.com", "objects.githubusercontent.com",
                         "github-releases.githubusercontent.com"}
        if (getattr(request, "allow_asset_redirect", False) and request.get_method() == "GET"
                and destination.scheme == "https" and destination.netloc in allowed_hosts):
            # Signed asset URLs need no token. Never pass credentials through a redirect.
            return Request(url, headers={"Accept": "application/octet-stream"})
        raise ReleaseError(f"Unexpected GitHub redirect to {destination.hostname!r}")


class GitHub:
    def __init__(self, repository, token):
        self.repository = repository.removeprefix("https://github.com/")
        self.prefix = f"/repos/{self.repository}"
        self.token = token
        self.opener = build_opener(GitHubAssetRedirect())

    def _open(self, method, endpoint, *, body=None, stream=None, binary=False):
        url = endpoint if endpoint.startswith("https://") else f"https://api.github.com{endpoint}"
        target = urlsplit(url)
        fail_unless(target.scheme == "https" and target.netloc in {"api.github.com", "uploads.github.com"}
                    and target.path.startswith(self.prefix + "/"), "Unsafe GitHub API route")
        headers = {"Authorization": f"Bearer {self.token}",
                   "Accept": "application/octet-stream" if binary else "application/vnd.github+json",
                   "X-GitHub-Api-Version": "2022-11-28"}
        data = None
        if body is not None:
            data = json.dumps(body).encode()
            headers["Content-Type"] = "application/json"
        elif stream is not None:
            data = stream
            headers["Content-Type"] = "application/octet-stream"
            headers["Content-Length"] = str(os.fstat(stream.fileno()).st_size)
        request = Request(url, method=method, headers=headers, data=data)
        request.allow_asset_redirect = binary
        try:
            return self.opener.open(request, timeout=60)
        except HTTPError as error:
            with error:
                detail = error.read(2048).decode("utf-8", "replace")
                remaining = error.headers.get("X-RateLimit-Remaining")
                retry_after = error.headers.get("Retry-After")
                status = error.code
                delay = None
                if status in {429, 500, 502, 503, 504}:
                    delay = 1
                if status == 403 and (remaining == "0" or retry_after or "rate limit" in detail.lower()):
                    delay = 1
                if delay is not None and retry_after and retry_after.isdigit():
                    delay = max(delay, int(retry_after))
                if delay is not None and remaining == "0":
                    reset = error.headers.get("X-RateLimit-Reset", "")
                    if reset.isdigit():
                        delay = max(delay, int(reset) - int(time.time()) + 1)
                if status in {401, 403} and delay is None:
                    detail = f"Check GitHub token and contents permissions. {detail}"
                raise GitHubError(f"GitHub {method} {target.path}: HTTP {status}: {detail}",
                                  status, delay) from error
        except (URLError, TimeoutError, OSError, http.client.HTTPException) as error:
            raise GitHubError(f"GitHub {method} {target.path}: {error}", retry_delay=1) from error

    def _json(self, method, endpoint, **kwargs):
        try:
            with self._open(method, endpoint, **kwargs) as response:
                data = response.read(MAX_METADATA_SIZE + 1)
        except (OSError, http.client.HTTPException) as error:
            raise GitHubError(f"Interrupted GitHub {method} response: {error}", retry_delay=1) from error
        fail_unless(len(data) <= MAX_METADATA_SIZE, "GitHub API response exceeds metadata size limit")
        return json.loads(data) if data else None

    def get(self, endpoint):
        return retry_read(lambda: self._json("GET", endpoint))

    def pages(self, endpoint):
        for page in range(1, 1001):
            items = self.get(f"{endpoint}?per_page=100&page={page}")
            fail_unless(isinstance(items, list), "Invalid GitHub paginated response")
            yield from items
            if len(items) < 100:
                return
        raise ReleaseError(f"GitHub pagination limit exceeded at {endpoint}")

    def find_release(self, tag):
        endpoint = f"{self.prefix}/releases/tags/{quote(tag, safe='')}"
        try:
            published = self.get(endpoint)
        except GitHubError as error:
            if error.status != 404:
                raise
        else:
            fail_unless(isinstance(published, dict) and published.get("tag_name") == tag,
                        f"GitHub returned unexpected release metadata for tag {tag!r}")
            return published
        # Drafts may only be visible in the authenticated release list.
        return next((item for item in self.pages(f"{self.prefix}/releases")
                     if item["tag_name"] == tag), None)

    def verify_tag(self, tag, commit):
        try:
            ref = self.get(f"{self.prefix}/git/ref/tags/{quote(tag, safe='/')}")
        except GitHubError as error:
            if error.status == 404:
                raise ReleaseError(f"Required tag {tag!r} is absent or inaccessible in {self.repository}") from error
            raise
        reference = ref["object"]
        for _ in range(8):
            if reference["type"] != "tag":
                break
            ref_tag = reference["sha"]
            fail_unless(matches(GIT_OBJECT_ID, ref_tag), "Invalid annotated Git tag object ID")
            reference = self.get(f"{self.prefix}/git/tags/{ref_tag}")["object"]
        fail_unless(reference["type"] == "commit" and reference["sha"] == commit,
                    f"Tag {tag!r} does not resolve to the tested source commit {commit}")

    def create_draft(self, manifest, title, notes):
        return self._json("POST", f"{self.prefix}/releases", body={
            "tag_name": manifest["tag"], "target_commitish": manifest["source_commit"],
            "name": title, "body": notes, "draft": True, "prerelease": False,
        })

    def assets(self, release_id):
        return list(self.pages(f"{self.prefix}/releases/{release_id}/assets"))

    def upload(self, release_id, name, path):
        query = urlencode({"name": name, "label": name})
        endpoint = f"https://uploads.github.com{self.prefix}/releases/{release_id}/assets?{query}"
        with path.open("rb") as stream:
            return self._json("POST", endpoint, stream=stream)

    def delete_starter(self, asset_id):
        self._json("DELETE", f"{self.prefix}/releases/assets/{asset_id}")

    def digest(self, asset_id, expected_size):
        def download():
            digest, size = hashlib.sha256(), 0
            try:
                with self._open("GET", f"{self.prefix}/releases/assets/{asset_id}", binary=True) as response:
                    while chunk := response.read(1024 * 1024):
                        size += len(chunk)
                        fail_unless(size <= expected_size, f"Asset ID {asset_id} exceeds expected size")
                        digest.update(chunk)
            except (OSError, http.client.HTTPException) as error:
                raise GitHubError(f"Interrupted download of asset ID {asset_id}: {error}", retry_delay=1) from error
            fail_unless(size == expected_size, f"Asset ID {asset_id} differs from expected size")
            return digest.hexdigest()
        return retry_read(download)

    def publish_draft(self, release_id):
        return self._json("PATCH", f"{self.prefix}/releases/{release_id}", body={"draft": False})


def wait_retry(error, attempt):
    if error.retry_delay is None or error.retry_delay > 60 or attempt >= MAX_ATTEMPTS - 1:
        raise error
    delay = min(60, max(error.retry_delay, 2 ** attempt))
    print(f"Retrying in {delay}s after {error}", file=sys.stderr)
    time.sleep(delay)


def retry_read(operation):
    for attempt in range(MAX_ATTEMPTS):
        try:
            return operation()
        except GitHubError as error:
            wait_retry(error, attempt)


def asset_label_matches(asset, name):
    return asset.get("label") in (name, LEGACY_LABEL_PREFIX + name)


def existing_asset(assets, name):
    selected = [asset for asset in assets if asset["name"].lower() == name.lower()
                or asset_label_matches(asset, name)]
    fail_unless(len(selected) <= 1, f"Ambiguous uploaded asset for {name}")
    return selected[0] if selected else None


def verify_uploaded(api, asset, name, size, sha256):
    validate_name(asset["name"])
    fail_unless(asset["state"] == "uploaded" and asset["size"] == size,
                f"Existing asset {asset['name']} does not match {name}: state or size differs")
    actual_digest = asset.get("digest")
    if actual_digest is None:
        actual_digest = "sha256:" + api.digest(asset["id"], size)
    fail_unless(actual_digest == "sha256:" + sha256,
                f"Existing asset {asset['name']} does not match {name}: bytes differ")


def ensure_uploaded(api, release, name, path, sha256, require_exact_name=False,
                    *, complete_published=False):
    release_id, draft = release["id"], release["draft"]
    size = path.stat().st_size
    for attempt in range(MAX_ATTEMPTS):
        assets = api.assets(release_id)
        asset = existing_asset(assets, name)
        manifest = existing_asset(assets, MANIFEST) if complete_published else None
        writable = draft or complete_published and (manifest is None or manifest["state"] == "starter")
        try:
            if asset and asset["state"] == "starter":
                fail_unless(writable and asset["size"] == 0
                            and asset_label_matches(asset, name),
                            f"Unowned or published starter asset for {name}; inspect the release manually")
                api.delete_starter(asset["id"])
                asset = None
            if asset is None:
                fail_unless(writable, f"Published release is missing {name}; publish a new revision and tag")
                uploaded = api.upload(release_id, name, path)
                asset = existing_asset(api.assets(release_id), name)
                fail_unless(asset is not None and asset["id"] == uploaded["id"],
                            f"GitHub did not list the asset it uploaded for {name}")
                print(f"Uploaded {name} as {asset['name']}")
            verify_uploaded(api, asset, name, size, sha256)
            if require_exact_name:
                fail_unless(asset["name"] == name, f"GitHub changed the required metadata filename {name}")
            return asset["name"]
        except GitHubError as error:
            # If a request reached GitHub but lost its response, look for the upload
            # by its stable label before retrying, including after a duplicate response.
            if error.status in {409, 422}:
                candidate = existing_asset(api.assets(release_id), name)
                if candidate is None:
                    raise
                error.retry_delay = 1
            if error.status == 404:
                raise ReleaseError(f"GitHub write refused for {name}: {error}. "
                                   "Check that the workflow has contents: write.") from error
            wait_retry(error, attempt)


def find_or_create_draft(api, manifest, title, notes):
    for attempt in range(MAX_ATTEMPTS):
        release = api.find_release(manifest["tag"])
        if release is not None:
            fail_unless(release["prerelease"] is False, "Refusing to modify a prerelease with this tag")
            return release
        try:
            return api.create_draft(manifest, title, notes)
        except GitHubError as error:
            if error.status in {409, 422}:
                release = api.find_release(manifest["tag"])
                if release is not None:
                    fail_unless(release["prerelease"] is False, "Tag already has a prerelease")
                    return release
            if error.status == 404:
                raise ReleaseError(f"GitHub draft creation refused: {error}. "
                                   "Check that the workflow has contents: write.") from error
            wait_retry(error, attempt)


def can_complete_published(api, release, files, digests):
    if release["draft"]:
        return False
    assets = api.assets(release["id"])
    manifest = existing_asset(assets, MANIFEST)
    if manifest and manifest["state"] != "starter":
        return False
    fail_unless(not release.get("immutable"),
                "GitHub marked this published release immutable; publish a new revision and tag")
    identified = set()
    has_checksums = existing_asset(assets, CHECKSUMS) is not None
    for name, path in files.items():
        asset = existing_asset(assets, name)
        if asset is None:
            fail_unless(not has_checksums or name == MANIFEST,
                        f"Published checksums precede missing asset {name}; inspect the release")
            continue
        fail_unless(asset["id"] not in identified, f"Ambiguous uploaded asset for {name}")
        identified.add(asset["id"])
        if asset["state"] == "starter":
            fail_unless(asset["size"] == 0 and asset_label_matches(asset, name),
                        f"Unowned starter asset for {name}; inspect the release")
        elif name not in {MANIFEST, CHECKSUMS}:
            verify_uploaded(api, asset, name, path.stat().st_size, digests[name])
    fail_unless(len(identified) == len(assets),
                "Published release contains assets outside the tested payload; inspect the release")
    return True


def publish(args, api=None, marker=None):
    manifest, files, digests = verify(args.directory, args.require_package)
    if marker is not None:
        check_marker(marker, manifest["repository"], manifest["tag"])
    if api is None:
        token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
        fail_unless(token, "Set GH_TOKEN or GITHUB_TOKEN for release publication")
        workflow_repository = os.environ.get("GITHUB_REPOSITORY")
        if workflow_repository:
            fail_unless(manifest["repository"] == f"https://github.com/{workflow_repository}",
                        "Staged manifest repository differs from this workflow repository")
        api = GitHub(manifest["repository"], token)
    tag = manifest["tag"]
    notes = args.notes_file.read_text() if args.notes_file else f"Source commit: {manifest['source_commit']}."
    api.verify_tag(tag, manifest["source_commit"])
    expected_release_id = getattr(args, "existing_release_id", None)
    if expected_release_id is None:
        release = find_or_create_draft(api, manifest, args.title or tag, notes)
    else:
        release = api.find_release(tag)
        fail_unless(release and release["id"] == expected_release_id
                    and not release["draft"] and not release["prerelease"],
                    f"Expected stable published release ID {expected_release_id} for {tag}")
    complete_published = (getattr(args, "complete_published", False)
                          and can_complete_published(api, release, files, digests))
    names = {}
    for name, path in sorted(files.items()):
        if name not in {MANIFEST, CHECKSUMS}:
            names[name] = ensure_uploaded(api, release, name, path, digests[name],
                                          complete_published=complete_published)
    fail_unless(len({name.lower() for name in names.values()}) == len(names),
                "GitHub normalized multiple assets to the same destination name")
    for entry in manifest["packages"]:
        entry["asset"] = names[entry["asset"]]
    manifest["packages"].sort(key=lambda item: item["asset"])
    validate_manifest(manifest, args.require_package)
    with tempfile.TemporaryDirectory() as temporary:
        metadata = Path(temporary)
        manifest_path = metadata / MANIFEST
        manifest_path.write_bytes(manifest_bytes(manifest))
        checksums_path = metadata / CHECKSUMS
        published_digests = {actual: digests[original] for original, actual in names.items()}
        published_digests[MANIFEST] = file_sha256(manifest_path)
        checksums_path.write_bytes(checksum_bytes(published_digests))
        # The manifest is the eligibility marker. Upload it only after every
        # distributed binary, supporting asset, and checksum file is verified.
        ensure_uploaded(api, release, CHECKSUMS, checksums_path, file_sha256(checksums_path), True,
                        complete_published=complete_published)
        if complete_published:
            api.verify_tag(tag, manifest["source_commit"])
        ensure_uploaded(api, release, MANIFEST, manifest_path, published_digests[MANIFEST], True,
                        complete_published=complete_published)
    if not release["draft"]:
        print(f"Published release {tag} contains all verified assets")
        return
    api.verify_tag(tag, manifest["source_commit"])
    for attempt in range(MAX_ATTEMPTS):
        try:
            result = api.publish_draft(release["id"])
        except GitHubError as error:
            current = api.find_release(tag)
            if current is not None and current["id"] == release["id"] and not current["draft"]:
                print(f"Published complete release {tag}")
                return
            wait_retry(error, attempt)
        else:
            fail_unless(result["id"] == release["id"] and not result["draft"],
                        f"GitHub did not publish the expected draft for {tag}")
            print(f"Published complete release {tag}")
            return


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    commands = cli.add_subparsers(dest="command", required=True)
    prepare = commands.add_parser("stage", help="build manifest and checksum metadata from tested artifacts")
    prepare.add_argument("--repository", required=True)
    prepare.add_argument("--tag", required=True)
    prepare.add_argument("--source-commit", required=True)
    prepare.add_argument("--suite-dir", action="append", required=True, metavar="SUITE=DIR")
    prepare.add_argument("--asset", action="append", type=Path, default=[], help="supporting artifact to publish")
    prepare.add_argument("--output", type=Path, required=True)
    check = commands.add_parser("verify", help="verify staged artifacts and all target coverage")
    check.add_argument("directory", type=Path)
    upload = commands.add_parser("publish", help="upload verified artifacts and publish a complete draft")
    upload.add_argument("directory", type=Path)
    upload.add_argument("--title")
    upload.add_argument("--notes-file", type=Path)
    upload.add_argument("--complete-published", action="store_true",
                        help="allow appending tested assets to a published release without a manifest")
    upload.add_argument("--existing-release-id", type=int,
                        help="require this stable release ID instead of creating a draft")
    for command in (prepare, check, upload):
        command.add_argument("--require-package", action="append", default=[])
    args = cli.parse_args()
    try:
        marker = load_marker(SOURCE_MARKER)
        tagged = os.environ.get("GITHUB_REF_TYPE") == "tag"
        if args.command == "stage":
            stage(args, marker, tagged=tagged)
        elif args.command == "verify":
            manifest, _, _ = verify(args.directory, args.require_package)
            check_marker(marker, manifest["repository"], manifest["tag"] if tagged else None)
            print(f"Verified {len(manifest['packages'])} distribution packages for {manifest['tag']}")
        else:
            publish(args, marker=marker)
    except (ReleaseError, OSError, ValueError, subprocess.SubprocessError) as error:
        cli.exit(1, f"debian release: {error}\n")


if __name__ == "__main__":
    main()
