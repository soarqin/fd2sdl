"""Prepare the official SDL3 Prefab archive for an Android Studio or Gradle build."""
import hashlib
from io import BytesIO
from pathlib import Path
import tempfile
from urllib.request import urlopen
from zipfile import ZipFile

VERSION = "3.4.20"
AAR = f"SDL3-{VERSION}.aar"
SHA256 = "e5eec5e3d0293cbe9ce5899d451eaaf00a5c9ed70c1e444b751932118714e170"


def main():
    target = Path(__file__).resolve().parent / "app" / "libs" / AAR
    if target.is_file() and hashlib.sha256(target.read_bytes()).hexdigest() == SHA256:
        return
    url = (f"https://github.com/libsdl-org/SDL/releases/download/release-{VERSION}/"
           f"SDL3-devel-{VERSION}-android.zip")
    with urlopen(url, timeout=120) as response, ZipFile(BytesIO(response.read())) as package:
        data = package.read(AAR)
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("SDL3 AAR SHA-256 mismatch")
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as output:
        output.write(data)
    Path(output.name).replace(target)


if __name__ == "__main__":
    main()
