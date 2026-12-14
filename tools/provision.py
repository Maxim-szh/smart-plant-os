#!/usr/bin/env python3
"""Create a fresh, physically provisioned lab installation. Never overwrite or flash."""
import argparse
import csv
import json
import os
from pathlib import Path
import re
import secrets
import uuid


def mac(value):
    if not re.fullmatch(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}", value):
        raise argparse.ArgumentTypeError("expected STA MAC xx:xx:xx:xx:xx:xx")
    result = bytes.fromhex(value.replace(":", ""))
    if result[0] & 1 or not any(result):
        raise argparse.ArgumentTypeError("unicast nonzero STA MAC required")
    return result


def pins(value):
    try:
        soil, tank, pump = map(int, value.split(","))
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected soil,tank,pump") from exc
    allowed = {0, 1, 3, 4, 5, 6, 7, 10}
    if soil not in {0, 1, 3, 4} or tank not in allowed or pump not in allowed or len({soil, tank, pump}) != 3:
        raise argparse.ArgumentTypeError("invalid/conflicting C3 pins; ADC1 only; exclude straps, USB, flash")
    return soil, tank, pump


IDF_COUNTRIES = {"01", "AT", "AU", "BE", "BG", "BR", "CA", "CH", "CN", "CY", "CZ", "DE", "DK", "EE", "ES", "FI", "FR", "GB", "GR", "HK", "HR", "HU", "IE", "IN", "IS", "IT", "JP", "KR", "LI", "LT", "LU", "LV", "MT", "MX", "NL", "NO", "NZ", "PL", "PT", "RO", "SE", "SI", "SK", "TW", "US"}


def generate(args):
    if not 0 <= len(args.node_mac) <= 10 or len(set([args.hub_mac, *args.node_mac])) != len(args.node_mac) + 1:
        raise ValueError("0..10 distinct Node STA MACs and a distinct Hub STA MAC required")
    if args.pins and len(args.pins) != len(args.node_mac):
        raise ValueError("supply --pins once per node, or omit all to disable hardware")
    if args.country not in IDF_COUNTRIES:
        raise ValueError("country is not supported by the pinned ESP-IDF 5.3.4 Wi-Fi country table; use 01 (world-safe mode) if your local rules permit")
    # Restrict this engineering profile to channels 1..11; local RF rules still apply.
    if not 1 <= args.channel <= 11:
        raise ValueError("engineering profile supports channels 1..11")
    wifi_ssid = getattr(args, "wifi_ssid", "") or ""
    wifi_password = getattr(args, "wifi_password", "") or ""
    password_bytes = wifi_password.encode("utf-8")
    if len(wifi_ssid.encode("utf-8")) > 32 or len(password_bytes) > 63:
        raise ValueError("Wi-Fi SSID must be <=32 bytes and password <=63 bytes")
    if wifi_ssid and (len(password_bytes) < 8 or any(byte < 0x20 or byte > 0x7e for byte in password_bytes)):
        raise ValueError("home Wi-Fi password must be 8..63 printable ASCII bytes")
    if not wifi_ssid and wifi_password:
        raise ValueError("home Wi-Fi password supplied without SSID")
    previous_umask = os.umask(0o077)
    try:
        args.output.mkdir(parents=True, exist_ok=False)
        web = None
        if getattr(args, "web", False):
            cert, key = args.output / "hub-cert.pem", args.output / "hub-key.pem"
            from cryptography import x509
            from cryptography.hazmat.primitives import hashes, serialization
            from cryptography.hazmat.primitives.asymmetric import ec
            from cryptography.x509.oid import NameOID
            from datetime import datetime, timedelta, timezone
            import ipaddress
            private = ec.generate_private_key(ec.SECP256R1())
            subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Smart Plant OS")])
            now = datetime.now(timezone.utc)
            certificate = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject)
                .public_key(private.public_key()).serial_number(x509.random_serial_number())
                .not_valid_before(now - timedelta(days=1)).not_valid_after(now + timedelta(days=3650))
                .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address("192.168.4.1"))]), critical=False)
                .sign(private, hashes.SHA256()))
            cert.write_bytes(certificate.public_bytes(serialization.Encoding.PEM))
            key.write_bytes(private.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.TraditionalOpenSSL, serialization.NoEncryption()))
            ap_pass = "smartplantos" if getattr(args, "legacy_ap", False) else secrets.token_hex(10)
            web = {"admin": secrets.token_hex(32), "ap_pass": ap_pass,
                   "cert": cert.read_text(encoding="utf-8"), "key": key.read_text(encoding="utf-8")}
            fingerprint = "SHA256 Fingerprint=" + ":".join(f"{b:02X}" for b in certificate.fingerprint(hashes.SHA256()))
            with (args.output / "access.json").open("x", encoding="utf-8") as access:
                scheme = getattr(args, "web_scheme", "https")
                json.dump({"setup_wifi": "SmartPlantOS", "url": f"{scheme}://192.168.4.1/setup",
                           "setup_wifi_password": web["ap_pass"], "admin_password": web["admin"],
                           "home_wifi_ssid": wifi_ssid or None, "certificate_sha256": fingerprint}, access, indent=2)
        pmk = secrets.token_bytes(16)
        devices = [secrets.token_bytes(6) for _ in range(len(args.node_mac) + 1)]
        plants = [uuid.uuid4().bytes for _ in devices]
        lmks = [secrets.token_bytes(16) for _ in args.node_mac]
        app_keys = [secrets.token_bytes(16) for _ in args.node_mac]
        manifest = {"format": 1, "channel": args.channel, "country": args.country, "devices": []}
        for index, address in enumerate([args.hub_mac, *args.node_mac]):
            role = 1 if index == 0 else 0
            name = "hub" if role else f"node-{index - 1}"
            rows = [["key", "type", "encoding", "value"], ["provision", "namespace", "", ""]]

            def data(key, encoding, value):
                rows.append([key, "data", encoding, value.hex() if isinstance(value, bytes) else value])

            for key, value in (("role", role), ("channel", args.channel), ("count", len(args.node_mac) if role else 1)):
                data(key, "u8", value)
            data("country", "string", args.country)
            for key, value in (("device", devices[index]), ("plant", plants[index]), ("pmk", pmk)):
                data(key, "hex2bin", value)
            peers = range(len(args.node_mac)) if role else [index - 1]
            for slot, node_index in enumerate(peers):
                pair = {
                    "mac": args.node_mac[node_index] if role else args.hub_mac,
                    "id": devices[node_index + 1] if role else devices[0],
                    "lmk": lmks[node_index], "app": app_keys[node_index],
                }
                for suffix, value in pair.items():
                    data(f"p{slot}{suffix}", "hex2bin", value)
            if not role and args.pins:
                for key, value in zip(("soil_pin", "tank_pin", "pump_pin"), args.pins[index - 1]):
                    data(key, "i32", value)
            if role and wifi_ssid:
                data("home_ssid", "string", wifi_ssid)
                data("home_pass", "string", wifi_password)
            if role and web:
                rows.append(["web", "namespace", "", ""])
                for key, value in web.items():
                    data(key, "string", value)
            with (args.output / f"{name}.csv").open("x", newline="", encoding="utf-8") as output:
                csv.writer(output).writerows(rows)
            manifest["devices"].append({"name": name, "mac": address.hex(":"), "device_id": "spo-" + devices[index].hex(),
                "plant_id": str(uuid.UUID(bytes=plants[index])), "hardware_enabled": bool(not role and args.pins)})
        passport = {"format": 1, "hub_id": "spo-" + devices[0].hex(), "hub_mac": args.hub_mac.hex(":"), "country": args.country, "channel": args.channel}
        with (args.output / "hub-passport.json").open("x", encoding="utf-8") as output:
            json.dump(passport, output, indent=2)
        with (args.output / "manifest.json").open("x", encoding="utf-8") as output:
            json.dump(manifest, output, indent=2)
            output.write("\n")
    finally:
        os.umask(previous_umask)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hub-mac", type=mac, required=True)
    parser.add_argument("--web", action="store_true", help="generate Hub HTTPS certificate and unique Wi-Fi/admin secrets; requires OpenSSL")
    parser.add_argument("--node-mac", type=mac, action="append", default=[])
    parser.add_argument("--pins", type=pins, action="append", help="verified soil,tank,pump GPIOs, once per Node; omitted => all disabled")
    parser.add_argument("--country", required=True)
    parser.add_argument("--channel", type=int, required=True)
    parser.add_argument("--wifi-ssid", default="", help="optional 2.4 GHz home Wi-Fi SSID; configure the router to use --channel")
    parser.add_argument("--wifi-password", default="", help="home Wi-Fi password (avoid shell history; prefer the installer prompt)")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        generate(args)
    except (ValueError, FileExistsError) as exc:
        parser.error(str(exc))
    print(f"Created {len(args.node_mac) + 1} private CSV files in {args.output}. Nothing was flashed.")
    print("Fresh lab installation only. Never restore these images over existing safety state with the same keys.")


if __name__ == "__main__":
    main()
