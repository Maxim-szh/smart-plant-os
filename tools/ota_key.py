#!/usr/bin/env python3
"""Initialize a local signing key once. Never replace a lost key during a build."""
import os
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import rsa


def key_path():
    default = Path(__file__).resolve().parents[1] / "secrets/ota-signing-key.pem"
    return Path(os.environ.get("SP_OTA_SIGNING_KEY", default)).expanduser().absolute()


def generate(path):
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    key = rsa.generate_private_key(public_exponent=65537, key_size=3072)
    pem = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.TraditionalOpenSSL,
                            serialization.NoEncryption())
    fd = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    with os.fdopen(fd, "wb") as stream:
        stream.write(pem)


if __name__ == "__main__":
    try:
        generate(key_path())
    except FileExistsError:
        raise SystemExit("Ключ уже существует. Замена отменена.")
    print("Ключ OTA создан. Сохраните резервную копию вне репозитория и используйте тот же ключ для обновлений.")
