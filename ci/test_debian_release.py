"""Exercise the release contract and publisher against actual .deb fixtures."""

import argparse
from contextlib import redirect_stdout, redirect_stderr
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
from urllib.request import Request

import debian_release as release
import select_release_recovery as recovery


class FakeGitHub:
    def __init__(self):
        self.release = None
        self.uploaded = {}
        self.contents = {}
        self.events = []
        self.interrupt_upload = None
        self.interrupt_publish = False
        self.starter_upload = None
        self.reject_upload = False
        self.api_digest = False

    def verify_tag(self, tag, commit):
        self.events.append(("verify-tag", tag, commit))

    def find_release(self, tag):
        return None if self.release is None else self.release.copy()

    def create_draft(self, manifest, title, notes):
        self.events.append(("create-draft",))
        self.release = {"id": 7, "draft": True, "prerelease": False}
        return self.release.copy()

    def assets(self, release_id):
        return list(self.uploaded.values())

    def upload(self, release_id, name, path):
        self.events.append(("upload", name))
        if self.reject_upload:
            raise release.GitHubError("missing write permission", status=404)
        asset_id = len(self.contents) + 100
        actual_name = name.replace("+", ".")
        if actual_name in self.uploaded:
            raise release.GitHubError("asset exists", status=422)
        interrupted_starter = self.starter_upload == name
        contents = path.read_bytes() if not interrupted_starter else b""
        asset = {"id": asset_id, "name": actual_name, "label": release.LABEL_PREFIX + name,
                 "size": len(contents), "state": "starter" if interrupted_starter else "uploaded"}
        if self.api_digest:
            asset["digest"] = "sha256:" + hashlib.sha256(contents).hexdigest()
        self.uploaded[actual_name] = asset
        self.contents[asset_id] = contents
        if interrupted_starter:
            self.starter_upload = None
            raise release.GitHubError("server bad gateway", status=502, retry_delay=1)
        if self.interrupt_upload == name:
            self.interrupt_upload = None
            raise release.GitHubError("upload response lost", retry_delay=1)
        return asset

    def digest(self, asset_id, expected_size):
        self.events.append(("digest", asset_id))
        return hashlib.sha256(self.contents[asset_id]).hexdigest()

    def delete_starter(self, asset_id):
        item = next(item for item in self.uploaded.values() if item["id"] == asset_id)
        self.assert_starter(item)
        self.events.append(("delete-starter", item["name"]))
        del self.uploaded[item["name"]]

    @staticmethod
    def assert_starter(item):
        if item["state"] != "starter" or item["size"] != 0:
            raise AssertionError("Publisher attempted to delete a complete asset")

    def publish_draft(self, release_id):
        self.events.append(("publish-draft",))
        if not {release.MANIFEST, release.CHECKSUMS} <= self.uploaded.keys():
            raise AssertionError("Publisher tried to publish an incomplete release")
        self.release["draft"] = False
        if self.interrupt_publish:
            self.interrupt_publish = False
            raise release.GitHubError("draft publish response lost", retry_delay=1)
        return self.release.copy()


class ReleaseLookupTests(unittest.TestCase):
    def setUp(self):
        self.api = release.GitHub("https://github.com/bareboat-necessities/example", "fixture-token")

    def test_published_release_uses_exact_tag_even_if_list_is_stale(self):
        published = {"id": 7, "tag_name": "v1.0.0", "draft": False, "prerelease": False}
        with (patch.object(self.api, "get", return_value=published) as get,
              patch.object(self.api, "pages", return_value=[]) as pages):
            self.assertEqual(self.api.find_release("v1.0.0"), published)
        get.assert_called_once_with(f"{self.api.prefix}/releases/tags/v1.0.0")
        pages.assert_not_called()

    def test_missing_public_tag_falls_back_to_existing_draft(self):
        draft = {"id": 7, "tag_name": "v1.0.0", "draft": True, "prerelease": False}
        not_found = release.GitHubError("release not found", status=404)
        with (patch.object(self.api, "get", side_effect=not_found),
              patch.object(self.api, "pages", return_value=[draft]) as pages):
            self.assertEqual(self.api.find_release("v1.0.0"), draft)
        pages.assert_called_once_with(f"{self.api.prefix}/releases")

    def test_lookup_does_not_hide_permission_error(self):
        denied = release.GitHubError("permission denied", status=403)
        with (patch.object(self.api, "get", side_effect=denied),
              patch.object(self.api, "pages") as pages,
              self.assertRaisesRegex(release.GitHubError, "permission denied")):
            self.api.find_release("v1.0.0")
        pages.assert_not_called()


class PublisherTests(unittest.TestCase):
    def setUp(self):
        quiet = self.enterContext(redirect_stdout(io.StringIO()))
        self.enterContext(redirect_stderr(quiet))
        self.enterContext(patch.object(release.time, "sleep"))
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.staged = self.root / "staged"
        self.inputs = self.root / "inputs"
        self.notes = self.root / "notes.txt"
        self.notes.write_text("Release under test.\n")
        self.flags = argparse.Namespace(
            repository="bareboat-necessities/example",
            tag="v1.0.0",
            source_commit="1" * 40,
            suite_dir=[f"{suite}={self.inputs / suite}" for suite in release.SUITES],
            output=self.staged,
            asset=[],
            require_package=["example", "example-session"],
        )
        self.publish_args = argparse.Namespace(directory=self.staged, notes_file=self.notes,
                                               title="Example", require_package=self.flags.require_package)
        self.marker_path = self.root / "embarcos-pkg.json"
        self.marker = {"schema_version": 1, "url": f"https://github.com/{self.flags.repository}",
                       "release_tag": self.flags.tag, "name": "Example",
                       "description": "A package test fixture."}
        self.marker_path.write_text(json.dumps(self.marker))
        for suite, deb_number in (("bookworm", 12), ("trixie", 13)):
            version = f"1.0.0-1+deb{deb_number}u1+202612021936"
            for arch in ("amd64", "arm64", "armhf"):
                self.build(suite, "example", arch, version)
            self.build(suite, "example-session", "all", version)
            self.build(suite, "example-dbgsym", "amd64", version)

    def build(self, suite, package, arch, version):
        root = self.root / "build"
        control = root / "DEBIAN" / "control"
        control.parent.mkdir(parents=True, exist_ok=True)
        control.write_text(f"Package: {package}\nVersion: {version}\nArchitecture: {arch}\n"
                           "Maintainer: Fixture <fixture@example.com>\nDescription: Test fixture\n")
        directory = self.inputs / suite
        directory.mkdir(parents=True, exist_ok=True)
        path = directory / f"{package}_misleading_{suite}+{arch}.deb"
        subprocess.run(["dpkg-deb", "--build", "--root-owner-group", str(root), str(path)],
                       check=True, stdout=subprocess.DEVNULL)

    def test_staging_uses_internal_metadata_and_keeps_debug_support(self):
        release.stage(self.flags)
        manifest, files, _ = release.verify(self.staged)
        self.assertEqual(len(manifest["packages"]), 8)
        self.assertEqual(sum("-dbgsym" in name for name in files), 2)
        self.assertEqual({item["architecture"] for item in manifest["packages"]},
                         {"all", "armhf", "arm64", "amd64"})
        self.assertTrue(all(item["version"].startswith("1.0.0-1+deb")
                            and "misleading" in item["asset"] for item in manifest["packages"]))
        schema = Path(__file__).with_name("debian-packages.schema.json")
        if schema.is_file():
            try:
                import jsonschema
            except ModuleNotFoundError:
                return
            jsonschema.Draft202012Validator(json.loads(schema.read_text())).validate(manifest)

    def test_reject_missing_target(self):
        for path in (self.inputs / "trixie").glob("*armhf.deb"):
            path.unlink()
        with self.assertRaisesRegex(release.ReleaseError, "Incomplete target coverage"):
            release.stage(self.flags)
        self.assertFalse(self.staged.exists())

    def test_canonical_marker_governs_tagged_staging_and_publication(self):
        marker = release.load_marker(self.marker_path)
        self.flags.source_commit = "1" * 64
        release.stage(self.flags, marker, tagged=True)
        api = FakeGitHub()
        for field, value, error in (
            ("url", "https://github.com/example/different", "Release repository"),
            ("release_tag", "v0.9.0", "Release tag"),
        ):
            with self.subTest(field=field, value=value), self.assertRaisesRegex(release.ReleaseError, error):
                release.publish(self.publish_args, api, {**marker, field: value})
        self.assertEqual(api.events, [])
        release.publish(self.publish_args, api, marker)
        self.assertIn(("verify-tag", self.flags.tag, "1" * 64), api.events)

    def test_untagged_staging_allows_a_future_version(self):
        marker = release.load_marker(self.marker_path)
        self.flags.tag = "v1.0.1"
        with self.assertRaisesRegex(release.ReleaseError, "Release tag"):
            release.stage(self.flags, marker, tagged=True)
        self.assertFalse(self.staged.exists())
        release.stage(self.flags, marker)
        manifest, _, _ = release.verify(self.staged)
        self.assertEqual(manifest["tag"], self.flags.tag)

    def test_marker_rejects_extra_fields_and_invalid_values(self):
        for field, value, error in (
            ("architectures", ["amd64"], "Invalid package marker fields"),
            ("name", True, "Expected a nonempty string"),
            ("description", " ", "Expected a nonempty string"),
            ("release_tag", "..", "Invalid Git tag"),
        ):
            self.marker_path.write_text(json.dumps({**self.marker, field: value}))
            with self.subTest(field=field, value=value), self.assertRaisesRegex(release.ReleaseError, error):
                release.load_marker(self.marker_path)

    def test_marker_requires_integer_schema_version_one(self):
        for version in (True, 1.0, "1", 2):
            self.marker_path.write_text(json.dumps({**self.marker, "schema_version": version}))
            with self.subTest(version=version), self.assertRaisesRegex(release.ReleaseError, "schema_version"):
                release.load_marker(self.marker_path)

    def test_reject_malformed_and_untrusted_entries(self):
        release.stage(self.flags)
        manifest, _, _ = release.verify(self.staged)
        for key, bad_value in (("asset", "../path.deb"), ("suite", []),
                               ("version", "-e"), ("architecture", {}), ("size", True)):
            with self.subTest(key=key):
                entry = manifest["packages"][0]
                previous, entry[key] = entry[key], bad_value
                with self.assertRaises(release.ReleaseError):
                    release.validate_manifest(manifest)
                entry[key] = previous

    def test_stage_rejects_tampering_even_with_updated_checksums(self):
        release.stage(self.flags)
        manifest, files, _ = release.verify(self.staged)
        entry = next(item for item in manifest["packages"] if item["package"] == "example")
        old_version = entry["version"]
        entry["version"] = "9.9.9"
        with self.assertRaisesRegex(release.ReleaseError, "builds disagree"):
            release.validate_manifest(manifest)
        entry["sha256"] = "0" * 64
        entry["version"] = old_version
        files[release.MANIFEST].write_bytes(release.manifest_bytes(manifest))
        files[release.CHECKSUMS].write_bytes(release.checksum_bytes(
            {name: release.file_sha256(path) for name, path in files.items() if name != release.CHECKSUMS}))
        with self.assertRaisesRegex(release.ReleaseError, "binary metadata differs"):
            release.verify(self.staged)

    def test_publish_uses_actual_github_names_and_reruns_without_writes(self):
        release.stage(self.flags)
        api = FakeGitHub()
        release.publish(self.publish_args, api)
        uploaded_manifest = json.loads(api.contents[api.uploaded[release.MANIFEST]["id"]])
        uploaded_packages = uploaded_manifest["packages"]
        self.assertEqual({item["asset"] for item in uploaded_packages},
                         {name for name in api.uploaded if "-dbgsym" not in name and name.endswith(".deb")})
        self.assertTrue(all("+" not in item["asset"] and "+" in item["version"] for item in uploaded_packages))
        for item in uploaded_packages:
            with self.subTest(asset=item["asset"]):
                self.assertTrue(item["version"].endswith("+202612021936"))
                self.assertTrue(api.uploaded[item["asset"]]["label"].startswith(release.LABEL_PREFIX))
                self.assertFalse(item["asset"].startswith(release.LABEL_PREFIX))
        checksums = api.contents[api.uploaded[release.CHECKSUMS]["id"]].decode()
        self.assertEqual({line.split("  ", 1)[1] for line in checksums.splitlines()},
                         api.uploaded.keys() - {release.CHECKSUMS})
        self.assertEqual(api.events[-1], ("publish-draft",))
        self.assertLess(api.events.index(("upload", release.CHECKSUMS)),
                        api.events.index(("upload", release.MANIFEST)))
        api.events.clear()
        release.publish(self.publish_args, api)
        self.assertFalse([event for event in api.events if event[0] not in {"verify-tag", "digest"}])

    def test_resume_partial_upload_and_lost_publish_response(self):
        release.stage(self.flags)
        api = FakeGitHub()
        api.api_digest = True
        api.interrupt_upload = "example_misleading_bookworm+armhf.deb"
        api.starter_upload = "example_misleading_trixie+armhf.deb"
        api.interrupt_publish = True
        release.publish(self.publish_args, api)
        self.assertFalse(api.release["draft"])
        self.assertEqual(api.events.count(("upload", "example_misleading_bookworm+armhf.deb")), 1)
        self.assertEqual(api.events.count(("upload", "example_misleading_trixie+armhf.deb")), 2)
        self.assertEqual(api.events.count(("delete-starter", "example_misleading_trixie.armhf.deb")), 1)
        self.assertFalse([event for event in api.events if event[0] == "digest"])

    def test_conflicting_existing_bytes_never_replaced(self):
        release.stage(self.flags)
        api = FakeGitHub()
        release.publish(self.publish_args, api)
        asset = api.uploaded["example_misleading_bookworm.amd64.deb"]
        api.contents[asset["id"]] = b"x" * asset["size"]
        api.events.clear()
        with self.assertRaisesRegex(release.ReleaseError, "bytes differ"):
            release.publish(self.publish_args, api)
        self.assertFalse([event for event in api.events if event[0] not in {"verify-tag", "digest"}])

    def test_missing_asset_from_published_release_never_added(self):
        release.stage(self.flags)
        api = FakeGitHub()
        release.publish(self.publish_args, api)
        del api.uploaded["example_misleading_bookworm.amd64.deb"]
        api.events.clear()
        self.publish_args.complete_published = True
        with self.assertRaisesRegex(release.ReleaseError, "Published release is missing"):
            release.publish(self.publish_args, api)
        self.assertFalse([event for event in api.events if event[0] not in {"verify-tag", "digest"}])

    def test_recovery_completes_published_shell_with_manifest_last(self):
        release.stage(self.flags)
        api = FakeGitHub()
        api.release = {"id": 7, "draft": False, "prerelease": False}
        self.publish_args.complete_published = True
        self.publish_args.existing_release_id = 7
        api.starter_upload = release.MANIFEST
        manifest, files, _ = release.verify(self.staged)
        name = manifest["packages"][0]["asset"]
        existing = api.upload(7, name, files[name])
        api.events.clear()
        release.publish(self.publish_args, api)
        self.assertEqual(api.uploaded[existing["name"]]["id"], existing["id"])
        writes = [event for event in api.events if event[0] in {"upload", "delete-starter", "publish-draft"}]
        self.assertNotIn(("upload", name), writes)
        self.assertNotIn(("publish-draft",), writes)
        self.assertEqual(writes[-1], ("upload", release.MANIFEST))
        api.events.clear()
        release.publish(self.publish_args, api)
        self.assertFalse([event for event in api.events if event[0] not in {"verify-tag", "digest"}])

    def test_recovery_refuses_conflicting_bytes_before_any_write(self):
        release.stage(self.flags)
        api = FakeGitHub()
        api.release = {"id": 7, "draft": False, "prerelease": False}
        self.publish_args.complete_published = True
        manifest, files, _ = release.verify(self.staged)
        name = manifest["packages"][0]["asset"]
        asset = api.upload(7, name, files[name])
        api.contents[asset["id"]] = bytes(asset["size"])
        api.events.clear()
        with self.assertRaisesRegex(release.ReleaseError, "bytes differ"):
            release.publish(self.publish_args, api)
        self.assertFalse([event for event in api.events if event[0] not in {"verify-tag", "digest"}])

    def test_permission_error_leaves_draft_unpublished(self):
        release.stage(self.flags)
        api = FakeGitHub()
        api.reject_upload = True
        with self.assertRaisesRegex(release.ReleaseError, "contents: write"):
            release.publish(self.publish_args, api)
        self.assertTrue(api.release["draft"])
        self.assertEqual(len(api.uploaded), 0)

    def test_asset_redirect_drops_credentials_and_rejects_other_hosts(self):
        handler = release.GitHubAssetRedirect()
        request = Request("https://api.github.com/repos/example/example/releases/assets/1",
                          headers={"Authorization": "Bearer secret"})
        request.allow_asset_redirect = True
        redirected = handler.redirect_request(request, None, 302, "", {},
                                              "https://release-assets.githubusercontent.com/asset")
        self.assertIsNone(redirected.get_header("Authorization"))
        with self.assertRaisesRegex(release.ReleaseError, "Unexpected GitHub redirect"):
            handler.redirect_request(request, None, 302, "", {}, "https://example.invalid/asset")


class RecoverySelectionTests(unittest.TestCase):
    def test_only_completed_exact_tag_with_successful_stage_supplies_artifact(self):
        api = FakeGitHub()
        api.repository = "bareboat-necessities/example"
        api.prefix = "/repos/" + api.repository
        api.release = {"id": 7, "draft": False, "prerelease": False}
        tag, commit = "v1.0.0", "1" * 40
        valid = {"id": 5, "event": "push", "status": "completed", "head_branch": tag,
                 "head_sha": commit, "head_repository": {"full_name": api.repository}}
        runs = [{**valid, "id": 1, "event": "pull_request"},
                {**valid, "id": 2, "head_branch": "main"},
                {**valid, "id": 3, "head_sha": "2" * 40}, {**valid, "id": 4}, valid]
        api.get = lambda path: {
            f"{api.prefix}/actions/workflows/build.yml/runs": {"workflow_runs": runs},
            f"{api.prefix}/actions/runs/4/jobs": {"jobs": [{"name": recovery.STAGE_JOB, "conclusion": "failure"}]},
            f"{api.prefix}/actions/runs/5/jobs": {"jobs": [{"name": recovery.STAGE_JOB, "conclusion": "success"}]},
            f"{api.prefix}/actions/runs/5/artifacts": {"artifacts": [
                {"id": 6, "name": recovery.ARTIFACT, "expired": False, "digest": "sha256:" + "a" * 64}
            ]},
        }[path.split("?")[0]]
        self.assertEqual(recovery.select_recovery(api, tag, commit),
                         {"tag": tag, "commit": commit, "release_id": 7, "run_id": 5, "artifact_id": 6})
        self.assertIn(("verify-tag", tag, commit), api.events)


if __name__ == "__main__":
    unittest.main()
