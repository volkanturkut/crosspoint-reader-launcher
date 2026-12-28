#!/usr/bin/env python3
"""Windows-only test tool: advertises a BLE HID-over-GATT peripheral from the
PC's Bluetooth adapter, so the phone's BLE page turner (BleBridge.java /
ble_radio_android.cpp) can be exercised over a REAL BluetoothGatt link without
a physical remote.

GATT layout (HID service 0x1812):
  0x2A4A HID Information      read   [0x11, 0x01, 0x00, 0x02]
  0x2A4B Report Map           read   keyboard report id 1 (8 bytes), consumer report id 2 (2 bytes)
  0x2A4E Protocol Mode        read/write  [0x01]
  0x2A4D Report  id 1         notify/read, descriptor 0x2908 = [1, 1]  (input)
  0x2A4D Report  id 2         notify/read, descriptor 0x2908 = [2, 1]  (input)

Run:   python tools/ble_hid_peripheral.py [--pause 4]
It prints when a central subscribes, then (when --keys is given, default
"right,left,volup") sends those key reports with a pause between them:
  right  keyboard Right (0x4F)      -> next page
  left   keyboard Left  (0x50)      -> previous page
  volup  consumer Volume Up (0xE9)  -> next page
Requires: Bluetooth LE peripheral role on the Windows adapter and
`pip install winrt-runtime winrt-Windows.Devices.Bluetooth
winrt-Windows.Devices.Bluetooth.GenericAttributeProfile
winrt-Windows.Storage.Streams`.
"""
import argparse
import asyncio
import sys
import time
import uuid as uuid_mod

from winrt.windows.devices.bluetooth import genericattributeprofile as g
from winrt.windows.storage.streams import DataWriter

HID_UUID = "00001812-0000-1000-8000-00805f9b34fb"
UUID_HID_INFO = "00002a4a-0000-1000-8000-00805f9b34fb"
UUID_REPORT_MAP = "00002a4b-0000-1000-8000-00805f9b34fb"
UUID_REPORT = "00002a4d-0000-1000-8000-00805f9b34fb"
UUID_PROTOCOL_MODE = "00002a4e-0000-1000-8000-00805f9b34fb"
UUID_REPORT_REF = "00002908-0000-1000-8000-00805f9b34fb"

# Keyboard report id 1: modifiers(8) + reserved(8) + 6 key usages(8 each);
# Consumer report id 2: 16-bit usage.
REPORT_MAP = bytes([
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,        # Usage Page (Generic Desktop), Usage (Keyboard), Collection
    0x85, 0x01,                               # Report ID (1)
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,        # Usage Page (Keyboard), Usage Min/Max (modifiers)
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
    0x81, 0x02,                               # Input (modifier byte)
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,        # Input (reserved byte)
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65,
    0x81, 0x00,                               # Input (6 key array)
    0xC0,                                     # End Collection
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,        # Usage Page (Consumer), Usage (Consumer Control), Collection
    0x85, 0x02,                               # Report ID (2)
    0x19, 0x00, 0x2A, 0x3C, 0x02, 0x15, 0x00, 0x26, 0x3C, 0x02,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00,        # 16-bit usage
    0xC0,                                     # End Collection
])

KEYS = {
    "right": (1, bytes([0x00, 0x00, 0x4F, 0, 0, 0, 0, 0])),
    "left": (1, bytes([0x00, 0x00, 0x50, 0, 0, 0, 0, 0])),
    "pageup": (1, bytes([0x00, 0x00, 0x4B, 0, 0, 0, 0, 0])),
    "volup": (2, bytes([0xE9, 0x00])),
    "voldown": (2, bytes([0xEA, 0x00])),
}
RELEASES = {1: bytes(8), 2: bytes(2)}


def buf(data: bytes):
    w = DataWriter()
    for b in data:
        w.write_byte(b)
    return w.detach_buffer()


class Remote:
    def __init__(self):
        self.report1 = None
        self.report2 = None
        self.subscribed = asyncio.Event()
        self.connected = 0

    def _on_sub(self, sender, args):
        try:
            n = len(list(sender.subscribed_clients))
        except Exception:
            n = -1
        print("[peripheral] subscribed clients on %s: %s" % (sender.uuid, n), flush=True)
        if n > 0:
            self.subscribed.set()

    async def start(self):
        result = await g.GattServiceProvider.create_async(uuid_mod.UUID(HID_UUID))
        print("[peripheral] create_async(HID 0x1812): error=%s" % result.error, flush=True)
        provider = result.service_provider
        if provider is None or result.error != 0:
            raise SystemExit("cannot create GATT service provider (error %s)" % result.error)
        self.provider = provider
        svc = provider.service

        async def add_char(uuid, props, static, write=False):
            p = g.GattLocalCharacteristicParameters()
            p.characteristic_properties = props
            p.static_value = buf(static)
            p.read_protection_level = g.GattProtectionLevel.PLAIN
            p.write_protection_level = g.GattProtectionLevel.PLAIN
            r = await svc.create_characteristic_async(uuid_mod.UUID(uuid), p)
            if r.error != 0 or r.characteristic is None:
                raise SystemExit("create_characteristic %s failed: %s" % (uuid, r.error))
            f = r.characteristic

            def on_write(sender, args):
                try:
                    req = args.get_request()
                    req.respond()
                    print("[peripheral] write on %s" % sender.uuid, flush=True)
                except Exception as ex:
                    print("[peripheral] write handler: %r" % ex, flush=True)
            if write:
                f.add_write_requested(on_write)
            return f

        P = g.GattCharacteristicProperties
        await add_char(UUID_HID_INFO, P.READ, bytes([0x11, 0x01, 0x00, 0x02]))
        await add_char(UUID_REPORT_MAP, P.READ, REPORT_MAP)
        await add_char(UUID_PROTOCOL_MODE, P.READ | P.WRITE, bytes([0x01]), write=True)
        self.report1 = await add_char(UUID_REPORT, P.READ | P.NOTIFY, bytes(8))
        self.report2 = await add_char(UUID_REPORT, P.READ | P.NOTIFY, bytes(2))

        for rep, ref in ((self.report1, bytes([1, 1])), (self.report2, bytes([2, 1]))):
            dp = g.GattLocalDescriptorParameters()
            dp.static_value = buf(ref)
            dp.read_protection_level = g.GattProtectionLevel.PLAIN
            dr = await rep.create_descriptor_async(uuid_mod.UUID(UUID_REPORT_REF), dp)
            print("[peripheral] Report Reference descriptor: error=%s" % dr.error, flush=True)

        self.report1.add_subscribed_clients_changed(self._on_sub)
        self.report2.add_subscribed_clients_changed(self._on_sub)

        adv = g.GattServiceProviderAdvertisingParameters()
        adv.is_discoverable = True
        adv.is_connectable = True
        provider.start_advertising_with_parameters(adv)
        await asyncio.sleep(1.0)
        st = provider.advertisement_status
        if st != g.GattServiceProviderAdvertisementStatus.STARTED:
            # Windows occasionally reports the first start as aborted: stop, wait, retry once.
            print("[peripheral] start reported status %s, retrying" % st, flush=True)
            try:
                provider.stop_advertising()
            except Exception:
                pass
            await asyncio.sleep(1.0)
            provider.start_advertising_with_parameters(adv)
            await asyncio.sleep(1.0)
            st = provider.advertisement_status
        print("[peripheral] advertising HID service (status %s)" % st, flush=True)

    @staticmethod
    def _local_name():
        try:
            from winrt.windows.devices.bluetooth import BluetoothAdapter
            # local name is the PC's Bluetooth name; not all stacks expose it here
            return "PC Bluetooth"
        except Exception:
            return "PC"

    async def send(self, name, pause):
        report_id, data = KEYS[name]
        ch = self.report1 if report_id == 1 else self.report2
        await ch.notify_value_async(buf(data))
        print("[peripheral] notified report id %d %s (%s)" % (report_id, data.hex(), name), flush=True)
        await asyncio.sleep(pause)
        await ch.notify_value_async(buf(RELEASES[report_id]))
        print("[peripheral] notified release report id %d" % report_id, flush=True)

    async def run(self, keys, pause, wait):
        await self.start()
        if wait:
            try:
                await asyncio.wait_for(self.subscribed.wait(), timeout=wait)
                print("[peripheral] a central subscribed; sending keys in 1.5 s", flush=True)
            except asyncio.TimeoutError:
                print("[peripheral] no subscription within %d s" % wait, flush=True)
                return
            await asyncio.sleep(1.5)
        for k in keys:
            await self.send(k, pause)
        print("[peripheral] done, keeping the advertisement for 5 s", flush=True)
        await asyncio.sleep(5)
        self.provider.stop_advertising()
        print("[peripheral] advertising stopped", flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keys", default="right,left,volup")
    ap.add_argument("--pause", type=float, default=4.0)
    ap.add_argument("--wait", type=float, default=90.0)
    args = ap.parse_args()
    keys = [k.strip() for k in args.keys.split(",") if k.strip() in KEYS]
    asyncio.run(Remote().run(keys, args.pause, args.wait))


if __name__ == "__main__":
    sys.exit(main())
