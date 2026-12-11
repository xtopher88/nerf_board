// Web Bluetooth transport for link.js: finds a NERF-xxxx board, opens its config service and returns a link Client.
// Chrome and Edge on Windows, macOS, ChromeOS and Android. Not Firefox, not Safari. The page must be served over
// https or from localhost, and connect() must run from a click.
//
//   const board = await NerfBle.connect({ onEvent, onDisconnect, onLog });
//   board.client.exec('sys.info'); board.client.put('profiles/x/profile.json', text); board.disconnect();
(function (root) {
  'use strict';
  const SERVICE = 'b1a57e40-0001-4f58-9a2b-6e6572660001';
  const RX_CHAR = 'b1a57e40-0002-4f58-9a2b-6e6572660001';   // requests, written by the page
  const TX_CHAR = 'b1a57e40-0003-4f58-9a2b-6e6572660001';   // replies and events, notified by the board
  const NAME_PREFIX = 'NERF-';

  function supported() { return !!(root.navigator && navigator.bluetooth && root.isSecureContext); }
  function whyNot() {
    if (!root.isSecureContext) return 'Bluetooth needs the page served over https or from localhost (python -m http.server, then http://localhost:8000)';
    if (!(root.navigator && navigator.bluetooth)) return 'This browser has no Web Bluetooth. Use Chrome or Edge (on an iPhone, the Bluefy browser)';
    return '';
  }

  async function connect(opts = {}) {
    if (!supported()) throw new Error(whyNot());
    const log = opts.onLog || (() => {});
    const device = opts.device || await navigator.bluetooth.requestDevice({
      filters: [{ namePrefix: NAME_PREFIX }, { services: [SERVICE] }],
      optionalServices: [SERVICE, 'battery_service'],
    });
    return open(device, opts, log);
  }

  async function open(device, opts, log) {
    let client = null, rx = null, writeSize = 20, closed = false;
    const t0 = performance.now();
    const onGone = () => {
      if (closed) return; closed = true;
      if (client) client.close('the board disconnected');
      if (opts.onDisconnect) opts.onDisconnect();
    };
    device.addEventListener('gattserverdisconnected', onGone);
    try {
      const server = await device.gatt.connect();
      const svc = await server.getPrimaryService(SERVICE);
      rx = await svc.getCharacteristic(RX_CHAR);
      const tx = await svc.getCharacteristic(TX_CHAR);
      // Without response where the board offers it: a write with response waits a connection interval or more for
      // each piece. Nothing is lost (the link layer retransmits), and requests go one at a time.
      const noResp = rx.properties.writeWithoutResponse && rx.writeValueWithoutResponse;
      const writePiece = noResp ? p => rx.writeValueWithoutResponse(p) : p => (rx.writeValueWithResponse ? rx.writeValueWithResponse(p) : rx.writeValue(p));
      client = new NerfLink.Client(async frame => {
        for (let i = 0; i < frame.length; i += writeSize) await writePiece(frame.slice(i, i + writeSize));
      }, { onEvent: opts.onEvent, onLog: log, timeoutMs: opts.timeoutMs });
      tx.addEventListener('characteristicvaluechanged', e => {
        const v = e.target.value;
        client.receive(new Uint8Array(v.buffer, v.byteOffset, v.byteLength));
      });
      await tx.startNotifications();
      // Web Bluetooth does not tell the page the MTU. hello does: until then, 20-byte writes fit any link.
      const hello = await client.start();
      writeSize = Math.max(20, Math.min(512, (hello.mtu || 23) - 3));
      log(`connected to ${device.name} in ${((performance.now() - t0) / 1000).toFixed(1)} s, MTU ${hello.mtu}, ${noResp ? 'writes without response' : 'writes with response'} of ${writeSize} B`);
      let battery = null;
      try { battery = await (await server.getPrimaryService('battery_service')).getCharacteristic('battery_level'); } catch (e) { /* optional */ }
      return {
        device, client, hello, name: device.name || hello.name,
        get connected() { return !closed && device.gatt.connected; },
        get writeSize() { return writeSize; },
        async batteryPercent() { if (!battery) return null; return (await battery.readValue()).getUint8(0); },
        disconnect() { device.removeEventListener('gattserverdisconnected', onGone); closed = true; if (client) client.close('disconnected'); if (device.gatt.connected) device.gatt.disconnect(); if (opts.onDisconnect) opts.onDisconnect(); },
      };
    } catch (e) {
      device.removeEventListener('gattserverdisconnected', onGone);
      if (device.gatt.connected) device.gatt.disconnect();
      throw e;
    }
  }

  root.NerfBle = { SERVICE, RX_CHAR, TX_CHAR, NAME_PREFIX, supported, whyNot, connect };
})(typeof self !== 'undefined' ? self : this);
