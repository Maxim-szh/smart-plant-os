"""Verify an actual build with the owner key, a different key and a changed byte."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from ota_key import generate
from package_firmware import verify_image


def must_reject(config, project, image):
    try:
        verify_image(config, project, image)
    except subprocess.CalledProcessError:
        return
    raise AssertionError("Invalid image accepted")


def check(build):
    config = json.loads((build / "config/sdkconfig.json").read_text())
    description = json.loads((build / "project_description.json").read_text())
    project = description["project_path"]
    app = build / (description["project_name"] + ".bin")
    verify_image(config, project, app)
    with tempfile.TemporaryDirectory() as tmp:
        key = Path(tmp) / "other.pem"
        generate(key)
        try:
            generate(key)
        except FileExistsError:
            pass
        else:
            raise AssertionError("Signing key overwritten")
        must_reject(dict(config, SECURE_BOOT_SIGNING_KEY=str(key)), project, app)
        data = bytearray(app.read_bytes())
        altered = Path(tmp) / "changed.bin"
        altered.write_bytes(data[:-4096])
        must_reject(config, project, altered)
        data[512] ^= 1
        altered.write_bytes(data)
        must_reject(config, project, altered)
    print("PASS: verified signature and rejected wrong key, missing signature and altered payload")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
