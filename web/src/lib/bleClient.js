export const BLE_SERVICE_UUID = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
export const BLE_CHAR_TELEMETRY_UUID = '6e400002-b5a3-f393-e0a9-e50e24dcca9e';
export const BLE_CHAR_COMMAND_UUID = '6e400003-b5a3-f393-e0a9-e50e24dcca9e';
export const BLE_CHAR_CONFIG_UUID = '6e400004-b5a3-f393-e0a9-e50e24dcca9e';
export const BLE_CHAR_OTA_UUID = '6e400005-b5a3-f393-e0a9-e50e24dcca9e';
export const BLE_CHAR_RIDES_UUID = '6e400006-b5a3-f393-e0a9-e50e24dcca9e';

const encoder = new TextEncoder();
const decoder = new TextDecoder();

export function isWebBluetoothSupported() {
  return typeof navigator !== 'undefined' && Boolean(navigator.bluetooth);
}

export async function sha256Hex(arrayBuffer) {
  const hashBuf = await crypto.subtle.digest('SHA-256', arrayBuffer);
  return Array.from(new Uint8Array(hashBuf))
    .map((b) => b.toString(16).padStart(2, '0'))
    .join('');
}

export class WsbBleClient {
  constructor() {
    this.device = null;
    this.server = null;
    this.chars = {};
    this.onTelemetry = null;
    this.onDisconnect = null;
    this.onOtaEvent = null;
    this._otaWaiter = null;
    this._rideWaiter = null;
    this._boundDisconnect = this._handleDisconnect.bind(this);
    this._boundTelemetry = this._handleTelemetryNotify.bind(this);
    this._boundOta = this._handleOtaNotify.bind(this);
    this._boundRides = this._handleRidesNotify.bind(this);
  }

  get connected() {
    return Boolean(this.device?.gatt?.connected);
  }

  get deviceName() {
    return this.device?.name || '';
  }

  async connect({ onTelemetry, onDisconnect, onOtaEvent } = {}) {
    if (!isWebBluetoothSupported()) {
      throw new Error('Web Bluetooth is not supported in this browser (use Chrome, Edge, or Bluefy)');
    }
    this.onTelemetry = onTelemetry || null;
    this.onDisconnect = onDisconnect || null;
    this.onOtaEvent = onOtaEvent || null;

    const dev = await navigator.bluetooth.requestDevice({
      filters: [{ services: [BLE_SERVICE_UUID] }, { namePrefix: 'WSB-CYD-' }],
      optionalServices: [BLE_SERVICE_UUID],
    });

    dev.addEventListener('gattserverdisconnected', this._boundDisconnect);
    const server = await dev.gatt.connect();
    const service = await server.getPrimaryService(BLE_SERVICE_UUID);

    const [telemetry, command, config, ota] = await Promise.all([
      service.getCharacteristic(BLE_CHAR_TELEMETRY_UUID),
      service.getCharacteristic(BLE_CHAR_COMMAND_UUID),
      service.getCharacteristic(BLE_CHAR_CONFIG_UUID),
      service.getCharacteristic(BLE_CHAR_OTA_UUID),
    ]);
    let rides = null;
    try {
      rides = await service.getCharacteristic(BLE_CHAR_RIDES_UUID);
    } catch {
      rides = null;
    }

    telemetry.addEventListener('characteristicvaluechanged', this._boundTelemetry);
    await telemetry.startNotifications();

    ota.addEventListener('characteristicvaluechanged', this._boundOta);
    await ota.startNotifications();

    if (rides) {
      rides.addEventListener('characteristicvaluechanged', this._boundRides);
      await rides.startNotifications();
    }

    this.device = dev;
    this.server = server;
    this.chars = { telemetry, command, config, ota, rides };
    return { name: dev.name || 'WSB-CYD', id: dev.id };
  }

  disconnect() {
    if (this.chars.telemetry) {
      try {
        this.chars.telemetry.removeEventListener('characteristicvaluechanged', this._boundTelemetry);
      } catch {}
    }
    if (this.chars.ota) {
      try {
        this.chars.ota.removeEventListener('characteristicvaluechanged', this._boundOta);
      } catch {}
    }
    if (this.chars.rides) {
      try {
        this.chars.rides.removeEventListener('characteristicvaluechanged', this._boundRides);
      } catch {}
    }
    if (this.device) {
      this.device.removeEventListener('gattserverdisconnected', this._boundDisconnect);
      if (this.device.gatt?.connected) {
        this.device.gatt.disconnect();
      }
    }
    this.device = null;
    this.server = null;
    this.chars = {};
  }

  _handleDisconnect() {
    if (this._otaWaiter) {
      this._otaWaiter.reject(new Error('Bluetooth disconnected'));
      this._otaWaiter = null;
    }
    if (this._rideWaiter) {
      this._rideWaiter.reject(new Error('Bluetooth disconnected'));
      this._rideWaiter = null;
    }
    if (this.onDisconnect) this.onDisconnect();
  }

  _handleRidesNotify(event) {
    if (!this._rideWaiter) return;
    const view = event.target.value;
    const bytes = new Uint8Array(view.buffer, view.byteOffset, view.byteLength);
    const w = this._rideWaiter;
    this._rideWaiter = null;
    if (bytes.length > 0 && bytes[0] === 0x02) {
      w.resolve({ kind: 'chunk', data: bytes.slice(1) });
      return;
    }
    try {
      const parsed = JSON.parse(decoder.decode(bytes));
      if (parsed.ev === 'error') {
        w.reject(new Error(parsed.msg || 'BLE ride sync error'));
      } else {
        w.resolve({ kind: 'json', data: parsed });
      }
    } catch (e) {
      w.reject(e);
    }
  }

  _requestRideOp(payload, timeoutMs = 10000) {
    if (!this.connected || !this.chars.rides) {
      return Promise.reject(new Error('Ride sync over Bluetooth is not supported on this firmware'));
    }
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        if (this._rideWaiter) {
          this._rideWaiter = null;
          reject(new Error('Timed out reading ride CSV over Bluetooth'));
        }
      }, timeoutMs);
      this._rideWaiter = {
        resolve: (v) => {
          clearTimeout(timer);
          resolve(v);
        },
        reject: (e) => {
          clearTimeout(timer);
          reject(e);
        },
      };
      this.chars.rides
        .writeValueWithResponse(encoder.encode(JSON.stringify(payload)))
        .catch((err) => {
          clearTimeout(timer);
          this._rideWaiter = null;
          reject(err);
        });
    });
  }

  async pullPendingRides({ onProgress } = {}) {
    const listResp = await this._requestRideOp({ op: 'list' });
    const files = listResp.data?.files || [];
    const out = [];
    for (let i = 0; i < files.length; i += 1) {
      const f = files[i];
      const chunks = [];
      let offset = 0;
      const total = Number(f.size) || 0;
      for (;;) {
        const res = await this._requestRideOp({ op: 'read', name: f.name, offset });
        if (res.kind === 'chunk') {
          if (res.data.length === 0) break;
          chunks.push(res.data);
          offset += res.data.length;
          onProgress?.({ file: f.name, index: i + 1, count: files.length, offset, total });
          if (total > 0 && offset >= total) break;
        } else if (res.data?.ev === 'eof') {
          break;
        } else {
          break;
        }
      }
      const merged = new Uint8Array(offset);
      let pos = 0;
      for (const c of chunks) {
        merged.set(c, pos);
        pos += c.length;
      }
      out.push({ name: f.name, bytes: merged });
    }
    return out;
  }

  async deleteSyncedRide(name) {
    await this._requestRideOp({ op: 'delete', name });
  }

  _handleTelemetryNotify(event) {
    try {
      const raw = decoder.decode(event.target.value);
      const parsed = JSON.parse(raw);
      if (this.onTelemetry) this.onTelemetry(parsed);
    } catch {
      // Ignore malformed notification frames
    }
  }

  _handleOtaNotify(event) {
    try {
      const raw = decoder.decode(event.target.value);
      const parsed = JSON.parse(raw);
      if (this.onOtaEvent) this.onOtaEvent(parsed);
      if (this._otaWaiter && this._otaWaiter.accept.includes(parsed.ev)) {
        const w = this._otaWaiter;
        this._otaWaiter = null;
        if (parsed.ev === 'error') {
          w.reject(new Error(parsed.msg || 'BLE OTA error on device'));
        } else {
          w.resolve(parsed);
        }
      }
    } catch {
      // Ignore non-JSON notification
    }
  }

  _waitForOtaEvents(accept, timeoutMs = 15000) {
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        if (this._otaWaiter) {
          this._otaWaiter = null;
          reject(new Error('Timed out waiting for ESP32 BLE OTA response'));
        }
      }, timeoutMs);
      this._otaWaiter = {
        accept,
        resolve: (v) => {
          clearTimeout(timer);
          resolve(v);
        },
        reject: (e) => {
          clearTimeout(timer);
          reject(e);
        },
      };
    });
  }

  async sendCommand(payload) {
    if (!this.connected || !this.chars.command) {
      throw new Error('Not connected over Bluetooth');
    }
    const bytes = encoder.encode(JSON.stringify(payload));
    await this.chars.command.writeValueWithResponse(bytes);
  }

  async readConfig() {
    if (!this.connected || !this.chars.config) {
      throw new Error('Not connected over Bluetooth');
    }
    const view = await this.chars.config.readValue();
    return JSON.parse(decoder.decode(view));
  }

  async writeConfig(patch) {
    if (!this.connected || !this.chars.config) {
      throw new Error('Not connected over Bluetooth');
    }
    const bytes = encoder.encode(JSON.stringify(patch));
    await this.chars.config.writeValueWithResponse(bytes);
  }

  async flashFirmware(arrayBuffer, { version = 'ble', sha256 = '', onProgress } = {}) {
    if (!this.connected || !this.chars.ota) {
      throw new Error('Connect to the ESP32 via Bluetooth first');
    }
    const fw = new Uint8Array(arrayBuffer);
    if (fw.length < 256) {
      throw new Error('Firmware binary is empty or too small');
    }
    if (fw[0] !== 0xe9) {
      throw new Error('Invalid ESP32 firmware binary (missing 0xE9 magic byte)');
    }

    const expectedSha = sha256 || (await sha256Hex(arrayBuffer));
    const readyPromise = this._waitForOtaEvents(['ready', 'error'], 15000);
    await this.chars.ota.writeValueWithResponse(
      encoder.encode(
        JSON.stringify({
          op: 'begin',
          size: fw.length,
          version,
          sha256: expectedSha,
        })
      )
    );
    await readyPromise;

    // 240-byte payload (+ 1-byte 0x01 framing header = 241 bytes) fits universal 247-byte BLE DLE MTU.
    const chunkSize = 240;
    let offset = 0;
    let chunkIndex = 0;
    while (offset < fw.length) {
      const end = Math.min(offset + chunkSize, fw.length);
      const packet = new Uint8Array(1 + (end - offset));
      packet[0] = 0x01;
      packet.set(fw.subarray(offset, end), 1);

      // Sync with response every 16 chunks so we never overrun NimBLE buffers
      if (chunkIndex % 16 === 15 || end === fw.length) {
        await this.chars.ota.writeValueWithResponse(packet);
      } else if (this.chars.ota.writeValueWithoutResponse) {
        await this.chars.ota.writeValueWithoutResponse(packet);
      } else {
        await this.chars.ota.writeValue(packet);
      }

      offset = end;
      chunkIndex += 1;
      if (onProgress) {
        onProgress(Math.round((offset * 100) / fw.length), offset, fw.length);
      }
    }

    const donePromise = this._waitForOtaEvents(['done', 'error'], 20000);
    await this.chars.ota.writeValueWithResponse(encoder.encode(JSON.stringify({ op: 'end' })));
    await donePromise;
    return { size: fw.length, sha256: expectedSha };
  }
}
