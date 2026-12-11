"""Verify and mirror a stable FluentHMI Studio GitHub Release to Tencent COS."""

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
from urllib.parse import urlsplit
from urllib.request import Request, urlopen


CONFIG = json.loads((Path(__file__).resolve().parents[1] / "update-config.json").read_text())
BASE = CONFIG["cosBase"]
HOST = urlsplit(BASE)
BUCKET, _, REGION, _ = HOST.hostname.split(".", 3)
PREFIX = HOST.path.strip("/")
RELEASES = f"{PREFIX}/releases/"
PRODUCT = "FluentHMI-Studio"
TAG = re.compile(r"v(\d+)\.(\d+)(?:\.(\d+))?")
SUFFIXES = ("windows-x64.zip", "macos-universal.zip", "linux-x64.deb", "linux-arm64.deb")
TYPES = {".zip": "application/zip", ".deb": "application/vnd.debian.binary-package",
         ".sha256": "text/plain; charset=utf-8"}
MAX_MANIFEST = 512 * 1024
ED25519_DER_HEADER = bytes.fromhex("302a300506032b6570032100")


def version(tag):
    match = TAG.fullmatch(tag)
    if not match:
        raise ValueError(f"Expected a stable release tag, got {tag!r}")
    return tuple(int(part or 0) for part in match.groups())


def digest(path, algorithm="sha256"):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, algorithm)


def prepare(dist, release):
    tag = release["tag_name"]
    version(tag)
    if release["draft"] or release["prerelease"]:
        raise ValueError("Expected an already published stable GitHub Release")
    if release["html_url"] != f"https://github.com/txp666/{PRODUCT}/releases/tag/{tag}":
        raise ValueError("GitHub Release belongs to a different project")
    upstream = {asset["name"]: asset for asset in release["assets"]}
    objects = []
    manifest = {"product": PRODUCT, "tag_name": tag, "body": release["body"] or "", "assets": []}
    for suffix in SUFFIXES:
        package_name = f"{PRODUCT}-{tag}-{suffix}"
        for name in (package_name, package_name + ".sha256"):
            path = dist / name
            row = upstream[name]
            size = path.stat().st_size
            sha = digest(path).hexdigest()
            if size <= 0 or row["size"] != size or row["digest"] != "sha256:" + sha:
                raise ValueError(f"{name} differs from the published GitHub asset")
            objects.append((path, size, sha))
        package, checksum = objects[-2:]
        if not re.fullmatch(rf"{package[2]} [ *]{re.escape(package_name)}\s*", checksum[0].read_text()):
            raise ValueError(f"Checksum does not name or match {package_name}")
        manifest["assets"].append({"name": package_name, "size": package[1], "sha256": package[2]})
    return manifest, objects


def openssl(*args):
    return subprocess.run(["openssl", *args], stdout=subprocess.PIPE, check=True).stdout


def sign_manifest(manifest, directory):
    key = directory / "private.pem"
    key.write_text(os.environ["FHMI_OTA_SIGNING_KEY"])
    key.chmod(0o600)
    if openssl("pkey", "-in", key, "-pubout", "-outform", "DER") != public_key():
        raise ValueError("OTA private key does not match update-config.json")
    payload = directory / "payload.json"
    payload.write_text(json.dumps(manifest, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    signature = openssl("pkeyutl", "-sign", "-rawin", "-inkey", key, "-in", payload)
    envelope = {"payload": base64.b64encode(payload.read_bytes()).decode(),
                "signature": base64.b64encode(signature).decode()}
    raw = json.dumps(envelope, separators=(",", ":")).encode() + b"\n"
    if len(raw) > MAX_MANIFEST:
        raise ValueError("OTA manifest exceeds the Studio feed size limit")
    return raw


def public_key():
    return ED25519_DER_HEADER + bytes.fromhex(CONFIG["publicKey"])


def verify_manifest(raw, directory):
    if len(raw) > MAX_MANIFEST:
        raise ValueError("OTA manifest exceeds the Studio feed size limit")
    envelope = json.loads(raw)
    public, signature, payload = [directory / name for name in ("public.der", "signature", "verified.json")]
    public.write_bytes(public_key())
    signature.write_bytes(base64.b64decode(envelope["signature"], validate=True))
    payload.write_bytes(base64.b64decode(envelope["payload"], validate=True))
    openssl("pkeyutl", "-verify", "-rawin", "-pubin", "-keyform", "DER",
            "-inkey", public, "-in", payload, "-sigfile", signature)
    return json.loads(payload.read_bytes())


def request(url, method="GET", **headers):
    return urlopen(Request(url, headers={"Accept-Encoding": "identity", **headers}, method=method), timeout=60)


def verify_public(tag, item):
    path, size, expected = item
    url = f"{BASE}/releases/{tag}/{path.name}"
    with request(url, "HEAD") as response:
        if response.geturl() != url or int(response.headers["Content-Length"]) != size:
            raise ValueError(f"Unexpected COS download URL or size for {path.name}")
    with request(url, Range="bytes=0-0") as response:
        if response.status != 206 or response.headers["Content-Range"] != f"bytes 0-0/{size}" or len(response.read(2)) != 1:
            raise ValueError(f"COS does not serve byte ranges for {path.name}")
    with request(url) as response:
        actual = hashlib.sha256()
        for block in iter(lambda: response.read(1024 * 1024), b""):
            actual.update(block)
        if actual.hexdigest() != expected:
            raise ValueError(f"Public COS SHA-256 differs for {path.name}")
    print(f"Verified COS size, range and SHA-256: {path.name}", flush=True)


def read_latest():
    with request(BASE + "/latest.json", **{"Cache-Control": "no-cache"}) as response:
        return response.read(MAX_MANIFEST + 1)


def current_manifest(client, directory):
    from botocore.exceptions import ClientError

    try:
        response = client.get_object(Bucket=BUCKET, Key=f"{PREFIX}/latest.json")
    except ClientError as error:
        if error.response["Error"]["Code"] in ("NoSuchKey", "404", "NotFound"):
            return None
        raise
    with response["Body"] as body:
        return verify_manifest(body.read(MAX_MANIFEST + 1), directory)


def make_client():
    import boto3
    from botocore.config import Config

    client = boto3.client("s3", endpoint_url=f"https://cos.{REGION}.myqcloud.com", region_name=REGION,
                         aws_access_key_id=os.environ["TENCENT_CLOUD_SECRET_ID"],
                         aws_secret_access_key=os.environ["TENCENT_CLOUD_SECRET_KEY"],
                         config=Config(signature_version="s3v4", s3={"addressing_style": "virtual"},
                                       request_checksum_calculation="when_required",
                                       response_checksum_validation="when_required"))
    if client.get_bucket_versioning(Bucket=BUCKET).get("Status") == "Enabled":
        raise ValueError("Disable COS bucket versioning to enforce create-only release objects")
    return client


def prevent_overwrite(request, **_):
    if f"/{PREFIX}/releases/" in request.url:
        request.headers["x-cos-forbid-overwrite"] = "true"


def upload(client, tag, item):
    from botocore.exceptions import ClientError

    path, size, _ = item
    md5 = base64.b64encode(digest(path, "md5").digest()).decode()
    try:
        with path.open("rb") as body:
            client.put_object(Bucket=BUCKET, Key=f"{PREFIX}/releases/{tag}/{path.name}", Body=body,
                              ContentLength=size, ContentMD5=md5, ACL="public-read",
                              ContentType=TYPES[path.suffix], CacheControl="public, max-age=31536000, immutable",
                              ContentDisposition=f'attachment; filename="{path.name}"')
    except ClientError as error:
        if error.response["ResponseMetadata"]["HTTPStatusCode"] not in (409, 412):
            raise
    verify_public(tag, item)


def release_objects(client):
    """Collect only shipped files and zero-byte version folder markers."""
    objects = {}
    for page in client.get_paginator("list_objects_v2").paginate(Bucket=BUCKET, Prefix=RELEASES):
        for item in page.get("Contents", []):
            key = item["Key"]
            if not key.startswith(RELEASES):
                continue
            tag, slash, name = key.removeprefix(RELEASES).partition("/")
            if not slash or not TAG.fullmatch(tag):
                continue
            stem = f"{PRODUCT}-{tag}-"
            package = name.startswith(stem) and name.removeprefix(stem).removesuffix(".sha256") in SUFFIXES
            if package or (not name and item["Size"] == 0):
                objects[key] = tag
    return objects


def older_keys(objects, active_tag):
    active = version(active_tag)
    return sorted(key for key, tag in objects.items() if version(tag) < active)


def prune(client, active_tag, objects):
    keys = older_keys(objects, active_tag)
    for key in keys:
        client.delete_object(Bucket=BUCKET, Key=key)
    if keys and older_keys(release_objects(client), active_tag):
        raise ValueError("COS still lists older release objects; rerun to finish cleanup")
    print(f"COS serves {active_tag}; removed {len(keys)} older release objects.", flush=True)


def audit_retention():
    client = make_client()
    with tempfile.TemporaryDirectory(prefix="fhmi-ota-audit-") as tmp:
        directory = Path(tmp)
        manifest = verify_manifest(read_latest(), directory)
        if current_manifest(client, directory) != manifest:
            raise ValueError("Public and authenticated COS manifests differ")
    tag = manifest["tag_name"]
    objects = release_objects(client)
    expected = {f"{RELEASES}{tag}/{PRODUCT}-{tag}-{suffix}{ext}"
                for suffix in SUFFIXES for ext in ("", ".sha256")}
    if not expected.issubset(objects):
        raise ValueError("The active COS release is missing one or more of its eight files")
    print(json.dumps({
        "active_release": tag,
        "mirrored_releases": sorted(set(t for key, t in objects.items() if not key.endswith("/")), key=version),
        "active_files": len(expected),
        "older_objects_to_prune": len(older_keys(objects, tag)),
    }), flush=True)


def run(dist, github_release, verify_only):
    manifest, objects = prepare(dist, github_release)
    tag = manifest["tag_name"]
    with tempfile.TemporaryDirectory(prefix="fhmi-ota-") as tmp:
        directory = Path(tmp)
        if verify_only:
            if verify_manifest(read_latest(), directory) != manifest:
                raise ValueError("Public COS manifest differs from the expected GitHub Release")
            with ThreadPoolExecutor(max_workers=4) as pool:
                list(pool.map(lambda item: verify_public(tag, item), objects))
            return

        raw = sign_manifest(manifest, directory)
        if verify_manifest(raw, directory) != manifest:
            raise ValueError("Signed manifest did not round-trip")
        client = make_client()
        previous = current_manifest(client, directory)
        if previous and previous != manifest and version(previous["tag_name"]) >= version(tag):
            raise ValueError("COS already serves this or a newer stable release")
        existing = release_objects(client)
        client.meta.events.register("before-sign.s3.PutObject", prevent_overwrite)
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(lambda item: upload(client, tag, item), objects))
        client.put_object(Bucket=BUCKET, Key=f"{PREFIX}/latest.json", Body=raw, ACL="public-read",
                          ContentType="application/json", CacheControl="no-store")
        if read_latest() != raw:
            raise ValueError("Public COS manifest differs from the uploaded bytes")
        prune(client, tag, existing)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dist", type=Path)
    parser.add_argument("--github-release", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--verify-only", action="store_true")
    mode.add_argument("--audit-retention", action="store_true", help="List release versions without writing to COS")
    args = parser.parse_args()
    if not args.verify_only and not all(os.environ.get(name) for name in (
            "TENCENT_CLOUD_SECRET_ID", "TENCENT_CLOUD_SECRET_KEY")):
        parser.error("Configure the project COS publisher credentials")
    if args.audit_retention:
        audit_retention()
    else:
        if not args.dist or not args.github_release:
            parser.error("Specify --dist and --github-release")
        if not args.verify_only and not os.environ.get("FHMI_OTA_SIGNING_KEY"):
            parser.error("Configure FHMI_OTA_SIGNING_KEY")
        run(args.dist, json.loads(args.github_release.read_bytes()), args.verify_only)
