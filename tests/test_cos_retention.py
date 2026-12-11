import importlib.util
from pathlib import Path
import unittest
from unittest.mock import Mock, patch


script = Path(__file__).resolve().parents[1] / "scripts" / "publish-cos.py"
spec = importlib.util.spec_from_file_location("publish_cos", script)
publish = importlib.util.module_from_spec(spec)
spec.loader.exec_module(publish)


def key(tag, name=None):
    name = f"FluentHMI-Studio-{tag}-windows-x64.zip" if name is None else name
    return f"{publish.RELEASES}{tag}/{name}"


class RetentionTest(unittest.TestCase):
    def test_prune_deletes_only_older_release_files_and_markers(self):
        client = Mock()
        paginate = client.get_paginator.return_value.paginate
        old = [key("v0.10.6"), key("v0.10.6") + ".sha256", key("v0.10.6", "")]
        others = [
            {"Key": key("v0.10.7"), "Size": 10},
            {"Key": key("v0.10.10"), "Size": 10},
            {"Key": key("v0.10.6", "readme.txt"), "Size": 10},
            {"Key": key("v0.10.6", "nested/" + key("v0.10.6").rsplit("/", 1)[1]), "Size": 10},
            {"Key": key("v0.10.6-rc.1"), "Size": 10},
            {"Key": f"{publish.PREFIX}/latest.json", "Size": 10},
        ]
        paginate.side_effect = [
            [{"Contents": [{"Key": k, "Size": 0} for k in old]}, {"Contents": others}],
            [{"Contents": others}],
        ]
        publish.prune(client, "v0.10.7", publish.release_objects(client))
        client.get_paginator.assert_called_with("list_objects_v2")
        paginate.assert_called_with(Bucket=publish.BUCKET, Prefix=publish.RELEASES)
        self.assertEqual([c.kwargs["Key"] for c in client.delete_object.call_args_list], sorted(old))

    def test_retention_waits_for_the_public_manifest(self):
        tag = "v0.10.7"
        manifest = {"tag_name": tag}
        for public_bytes in (b"inactive", b"signed"):
            with self.subTest(public_bytes=public_bytes):
                client = Mock()
                events = []
                previous = {"tag_name": "v0.10.6"}
                with (patch.object(publish, "prepare", return_value=(manifest, [("package", 1, "sha")])),
                      patch.object(publish, "sign_manifest", return_value=b"signed"),
                      patch.object(publish, "verify_manifest", return_value=manifest),
                      patch.object(publish, "current_manifest", return_value=previous),
                      patch.object(publish, "make_client", return_value=client),
                      patch.object(publish, "release_objects", return_value={key("v0.10.6"): "v0.10.6"}),
                      patch.object(publish, "upload", side_effect=lambda *_: events.append("verified")),
                      patch.object(publish, "read_latest", side_effect=lambda: events.append("readback") or public_bytes),
                      patch.object(publish, "prune", side_effect=lambda *_: events.append("pruned"))):
                    client.put_object.side_effect = lambda **_: events.append("activated")
                    if public_bytes == b"signed":
                        publish.run(None, {}, False)
                        self.assertEqual(events, ["verified", "activated", "readback", "pruned"])
                    else:
                        with self.assertRaisesRegex(ValueError, "manifest differs"):
                            publish.run(None, {}, False)
                        self.assertEqual(events, ["verified", "activated", "readback"])
