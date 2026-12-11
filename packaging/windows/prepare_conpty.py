"""Stage the verified x64 ConPTY redistributable for CMake."""

import base64
import gzip
import hashlib
from http.client import IncompleteRead
import io
import json
from pathlib import Path, PurePosixPath
from shutil import copyfile
import sys
import time
from urllib.error import HTTPError, URLError
from urllib.request import urlopen
from xml.etree import ElementTree
from zipfile import ZipFile


NAME = "microsoft.windows.console.conpty"
VERSION = "1.25.261109001"
FLAT = f"https://api.nuget.org/v3-flatcontainer/{NAME}/{VERSION}/{NAME}.{VERSION}.nupkg"


def fetch(url):
    for attempt in range(4):
        try:
            with urlopen(url, timeout=60) as response:
                data = response.read()
                return gzip.decompress(data) if response.headers.get("Content-Encoding") == "gzip" else data
        except (URLError, TimeoutError, ConnectionError, IncompleteRead) as e:
            if attempt == 3 or (isinstance(e, HTTPError) and e.code < 500 and e.code not in (408, 429)):
                raise
            time.sleep(2 ** attempt)


def package_hash():
    try:
        return fetch(FLAT + ".sha512").strip()
    except HTTPError as e:
        if e.code != 404:
            raise
    # NuGet also publishes the package hash in its catalog when the sidecar is unavailable.
    leaf = json.loads(fetch(f"https://api.nuget.org/v3/registration5-gz-semver2/{NAME}/{VERSION}.json"))
    entry = json.loads(fetch(leaf["catalogEntry"]))
    if (entry["id"].lower(), entry["version"], entry["packageHashAlgorithm"].upper()) != (NAME, VERSION, "SHA512"):
        raise ValueError("Unexpected NuGet catalog entry for ConPTY")
    return entry["packageHash"].encode("ascii")


def is_x64_pe(data):
    if data[:2] != b"MZ":
        return False
    offset = int.from_bytes(data[60:64], "little")
    return data[offset:offset + 6] == b"PE\x00\x00\x64\x86"


def stage(package, expected, dest):
    digest = base64.b64encode(hashlib.sha512(package).digest())
    if digest != expected:
        raise ValueError("ConPTY package differs from NuGet's SHA512")
    print(f"Verified {NAME} {VERSION} SHA512 {digest.decode()}")
    binaries = {}
    with ZipFile(io.BytesIO(package)) as archive:
        manifests = [m for m in archive.infolist() if m.filename.lower().endswith(".nuspec")]
        if len(manifests) != 1:
            raise ValueError("Expected one ConPTY nuspec in the package")
        manifest = ElementTree.fromstring(archive.read(manifests[0]))
        namespace, _, root = manifest.tag.rpartition("}")
        namespaces = {"": namespace[1:]} if namespace else None
        licenses = manifest.findall("metadata/license", namespaces) if root == "package" else []
        if (len(licenses) != 1 or licenses[0].get("type") != "expression"
                or licenses[0].text != "MIT" or len(licenses[0])):
            raise ValueError('ConPTY nuspec must declare <license type="expression">MIT</license>')
        for member in archive.infolist():
            if member.is_dir():
                continue
            path = PurePosixPath(member.filename.replace("\\", "/"))
            name = path.name
            if name.lower() in ("conpty.dll", "openconsole.exe"):
                data = archive.read(member)
                if is_x64_pe(data):
                    target = "conpty.dll" if name.lower() == "conpty.dll" else "OpenConsole.exe"
                    if target in binaries and binaries[target] != data:
                        raise ValueError(f"Multiple different x64 copies of {target}")
                    binaries[target] = data
                    print(f"x64 {member.filename}")
    if len(binaries) != 2:
        raise ValueError(f"Incomplete ConPTY package: x64 files {list(binaries)}")
    notice_dir = dest / "licenses" / "ConPTY"
    notice_dir.mkdir(parents=True, exist_ok=True)
    notice = Path(__file__).with_name("ConPTY-LICENSE.txt")
    copyfile(notice, notice_dir / notice.name)
    for name, data in binaries.items():
        (dest / name).write_bytes(data)


if __name__ == "__main__":
    package = fetch(f"https://www.nuget.org/api/v2/package/Microsoft.Windows.Console.ConPTY/{VERSION}")
    stage(package, package_hash(), Path(sys.argv[1]))
