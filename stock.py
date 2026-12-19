#!/usr/bin/env python3
"""Adds the stock firmware to the app's firmware list, so the app can take our effects off again.

  stock.py <tag> <manifest.json>

For each image in the list, the stock release <tag> (the one our firmware is built from) is asked for
the file with the same release name, and that file goes in the image's entry as "stock": its address,
size and SHA-256 sum as GitHub gives them. The app downloads it from there and checks it against these
before sending it. 2 MB boards get the gzipped file, as they do ours. Boards the stock release has no
file for get no "stock", and the app offers no way back for them.
"""
import json
import sys
import urllib.request

REPO = "wled/WLED"


def assets(tag):
    url = "https://api.github.com/repos/%s/releases/tags/%s" % (REPO, tag)
    req = urllib.request.Request(url, headers={"Accept": "application/vnd.github+json", "User-Agent": "strand-firmware-build"})
    with urllib.request.urlopen(req, timeout=30) as r:
        release = json.load(r)
    return {a["name"]: a for a in release["assets"]}


def entry(asset, plain=None):
    digest = asset.get("digest") or ""
    if not digest.startswith("sha256:"):
        sys.exit("stock.py: GitHub gave no SHA-256 for " + asset["name"])
    e = {"file": asset["name"], "url": asset["browser_download_url"], "bytes": asset["size"], "sha256": digest[7:]}
    if plain is not None:
        e["image"] = plain["size"]
    return e


def main(tag, path):
    have = assets(tag)
    version = tag.lstrip("v")
    with open(path) as f:
        manifest = json.load(f)
    missing = []
    for image in manifest["images"]:
        name = "WLED_%s_%s.bin" % (version, image["release"])
        image.pop("stock", None)
        if name not in have:
            missing.append(image["release"])
        elif image.get("room") and name + ".gz" in have:
            image["stock"] = entry(have[name + ".gz"], have[name])
        else:
            image["stock"] = entry(have[name])
    with open(path, "w") as f:
        json.dump(manifest, f, indent=1)
        f.write("\n")
    if missing:
        print("stock.py: no stock file for " + ", ".join(missing))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
