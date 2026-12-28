#!/usr/bin/env python3
"""Patch the CrossPoint Reader Calibre plugin so it talks to a device whose
HTTP port is not 80.

The upstream plugin (crosspoint-reader/calibre-plugins v0.2.10) assumes the
firmware's HTTP API is on port 80 (`http://<host>/api/files`, `/delete`,
`/mkdir`, `/download`, `/api/status`). On Android an app cannot bind port 80,
so the firmware's HTTP server runs on 8080 and the WebSocket server on 8081
(always HTTP + 1). The plugin discovers the WebSocket port by UDP, so the HTTP
port is simply `ws_port - 1`.

    python tools/patch_calibre_plugin.py <plugin.zip> [<out.zip>]

Writes the patched plugin (defaults to overwriting the input). Install it with
    calibre-customize --add-plugin <out.zip>
(remove %APPDATA%/calibre/plugins/CrossPoint Reader.zip first if already there).
"""
import sys
import zipfile

OLD = """    def _http_base(self):
        host = self.device_host or PREFS['host']
        return f'http://{host}'
"""

NEW = """    def _http_base(self):
        host = self.device_host or PREFS['host']
        # CrossPoint firmware serves HTTP on the WebSocket port minus one
        # (80/81 on the device, 8080/8081 on Android where port 80 cannot be bound).
        ws_port = self.device_port or PREFS['port']
        try:
            http_port = int(ws_port) - 1 if ws_port and int(ws_port) > 1 else 80
        except (TypeError, ValueError):
            http_port = 80
        if http_port == 80:
            return f'http://{host}'
        return f'http://{host}:{http_port}'
"""

# The optimizer's device profile is picked from /api/status "device"; the
# Android port reports the X4 Pro board tag, which is the same 480x800 layout.
OLD2 = """            if model in ('X3', 'X4'):
                self.device_model = model
"""
NEW2 = """            if model == 'xteink_x4_pro':
                model = 'X4'
            if model in ('X3', 'X4'):
                self.device_model = model
"""


def main() -> int:
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else src
    zin = zipfile.ZipFile(src)
    entries = {i.filename: zin.read(i.filename) for i in zin.infolist()}
    zin.close()
    drv = entries["driver.py"].decode("utf-8")
    if "http_port = int(ws_port) - 1" in drv:
        print("already patched")
        return 0
    if OLD not in drv:
        print("driver.py: _http_base() not found (plugin version changed?)")
        return 1
    drv = drv.replace(OLD, NEW, 1)
    if OLD2 in drv:
        drv = drv.replace(OLD2, NEW2, 1)
    entries["driver.py"] = drv.encode("utf-8")
    with zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED) as zout:
        for name, data in entries.items():
            zout.writestr(name, data)
    print("patched ->", dst)
    return 0


if __name__ == "__main__":
    sys.exit(main())
