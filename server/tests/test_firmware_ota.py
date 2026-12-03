"""Tests for OTA firmware release management, device download, and BLE telemetry relay."""
from __future__ import annotations

import hashlib

from app import store


def _setup_auth_and_device(client):
    store.upsert_user("admin", "secretpass", "Admin", "", "Researcher")
    dev_key = store.create_device("cyd-ota", name="OTA Unit", owner_username="admin")
    r = client.post("/api/auth/login", json={"username": "admin", "password": "secretpass"})
    assert r.status_code == 200
    return dev_key


def _fake_esp32_bin(tag: bytes = b"test-fw-1.1.0") -> bytes:
    # ESP32 app binaries always start with magic byte 0xE9
    return b"\xe9\x03\x02\x20" + tag + (b"\x00" * 512)


def test_firmware_upload_list_download_and_delete(client):
    dev_key = _setup_auth_and_device(client)
    raw = _fake_esp32_bin(b"release-1.1.0")
    expected_sha = hashlib.sha256(raw).hexdigest()

    # Initially no release
    r = client.get("/api/device/firmware/latest", headers={"X-Device-Id": "cyd-ota", "X-Device-Key": dev_key})
    assert r.status_code == 200
    assert r.json() == {"available": False}

    # Upload via multipart
    r = client.post(
        "/api/firmware/releases",
        data={"version": "1.1.0", "notes": "BLE + OTA support"},
        files={"file": ("firmware.bin", raw, "application/octet-stream")},
    )
    assert r.status_code == 200
    rel = r.json()
    assert rel["version"] == "1.1.0"
    assert rel["sha256"] == expected_sha
    assert rel["size_bytes"] == len(raw)
    assert rel["notes"] == "BLE + OTA support"

    # List releases
    r = client.get("/api/firmware/releases")
    assert r.status_code == 200
    assert len(r.json()) == 1

    # Device checks latest release (requires device auth)
    r = client.get("/api/device/firmware/latest")
    assert r.status_code == 401
    r = client.get("/api/device/firmware/latest", headers={"X-Device-Id": "cyd-ota", "X-Device-Key": dev_key})
    assert r.status_code == 200
    latest = r.json()
    assert latest["available"] is True
    assert latest["version"] == "1.1.0"
    assert latest["sha256"] == expected_sha
    assert latest["path"] == "/api/device/firmware/1.1.0.bin"

    # Device downloads binary
    r = client.get(latest["path"], headers={"X-Device-Id": "cyd-ota", "X-Device-Key": dev_key})
    assert r.status_code == 200
    assert r.content == raw
    assert r.headers["x-firmware-sha256"] == expected_sha

    # Browser downloads binary for BLE OTA
    r = client.get("/api/firmware/releases/1.1.0/download")
    assert r.status_code == 200
    assert r.content == raw

    # Delete release
    r = client.delete("/api/firmware/releases/1.1.0")
    assert r.status_code == 200
    assert not store.firmware_file_path(rel["filename"]).exists()
    assert client.get("/api/firmware/releases").json() == []


def test_firmware_rejects_invalid_magic_and_version(client):
    _setup_auth_and_device(client)

    r = client.post(
        "/api/firmware/releases",
        data={"version": "1.2.0"},
        files={"file": ("bad.bin", b"NOT_AN_ESP32_BIN", "application/octet-stream")},
    )
    assert r.status_code == 400
    assert "0xE9" in r.json()["detail"]

    r = client.post(
        "/api/firmware/releases",
        data={"version": "../evil"},
        files={"file": ("fw.bin", _fake_esp32_bin(), "application/octet-stream")},
    )
    assert r.status_code == 400


def test_ota_update_and_ble_commands(client, monkeypatch):
    _setup_auth_and_device(client)
    from app import mqtt_bridge

    published = []
    monkeypatch.setattr(mqtt_bridge, "publish_command", lambda d, p: (published.append((d, p)), True)[1])

    # ota_update before any release returns 404
    r = client.post("/api/devices/cyd-ota/command", json={"cmd": "ota_update"})
    assert r.status_code == 404

    raw = _fake_esp32_bin(b"release-1.3.0")
    client.post(
        "/api/firmware/releases",
        data={"version": "1.3.0"},
        files={"file": ("firmware.bin", raw, "application/octet-stream")},
    )

    r = client.post("/api/devices/cyd-ota/command", json={"cmd": "ota_update"})
    assert r.status_code == 200
    cmd = r.json()["command"]
    assert cmd["version"] == "1.3.0"
    assert cmd["sha256"] == hashlib.sha256(raw).hexdigest()
    assert cmd["path"] == "/api/device/firmware/1.3.0.bin"
    assert published[-1][1]["cmd"] == "ota_update"

    # ble_start / ble_stop commands update live state cleanly
    r = client.post("/api/devices/cyd-ota/command", json={"cmd": "ble_start"})
    assert r.status_code == 200
    assert r.json()["command"]["cmd"] == "ble_start"

    r = client.post("/api/devices/cyd-ota/command", json={"cmd": "ble_stop"})
    assert r.status_code == 200
    assert r.json()["command"]["cmd"] == "ble_stop"


def test_ble_ingest_enforces_gps_privacy_and_records_transport(client):
    _setup_auth_and_device(client)
    sample = {
        "device_id": "cyd-ota",
        "seq": 10,
        "gps": {"fix": True, "lat": 54.3757, "lon": 18.5987, "alt": 25.0, "sats": 7},
        "env": {"temp_c": 22.4, "humidity": 46.0, "pressure_hpa": 1012.5},
        "sys": {"rssi": -61, "heap": 140000, "fw": "1.1.0"},
    }

    # Default consent is 'pending' -> GPS stripped, env preserved, transport='ble'
    r = client.post("/api/devices/cyd-ota/ble-ingest", json=sample)
    assert r.status_code == 200
    assert r.json()["inserted"] == 1
    latest = store.latest_telemetry("cyd-ota")
    assert latest["transport"] == "ble"
    assert latest["temp_c"] == 22.4
    assert latest["gps_fix"] == 0
    assert latest["lat"] is None

    # Accept GPS with 500 m North offset
    r = client.put(
        "/api/devices/cyd-ota/config",
        json={"gps_consent": "accepted", "gps_offset_enabled": True, "gps_offset_north_m": 500.0, "gps_offset_east_m": 0.0},
    )
    assert r.status_code == 200

    sample2 = {**sample, "seq": 11}
    r = client.post("/api/devices/cyd-ota/ble-ingest", json=sample2)
    assert r.status_code == 200
    latest2 = store.latest_telemetry("cyd-ota")
    assert latest2["gps_fix"] == 1
    assert latest2["lat"] > 54.379

    # When board already applied offset (offset_applied=True), server does not double-shift
    sample3 = {**sample, "seq": 12, "gps": {**sample["gps"], "offset_applied": True}}
    r = client.post("/api/devices/cyd-ota/ble-ingest", json=sample3)
    assert r.status_code == 200
    latest3 = store.latest_telemetry("cyd-ota")
    assert abs(latest3["lat"] - 54.3757) < 1e-5
