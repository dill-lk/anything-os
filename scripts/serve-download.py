#!/usr/bin/env python3
"""
Download server for the Anything OS image.

The image is 300-400 MB, so it is served with HTTP range support: a browser
that is interrupted can resume instead of starting over, and a slow proxy is
less likely to lose the whole transfer.

Only files in the served directory are reachable, and only by name - no
directory listing, no path traversal. This is a release endpoint, not a file
manager.
"""

import hashlib
import html
import os
import re
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".")
PORT = int(os.environ.get("PORT", "3000"))
NAME = re.compile(r"^[A-Za-z0-9._-]+$")


def human(n):
    for unit in ("B", "KB", "MB", "GB"):
        if n < 1024 or unit == "GB":
            return f"{n:.0f} {unit}" if unit == "B" else f"{n:.1f} {unit}"
        n /= 1024.0


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stderr.write("%s - %s\n" % (self.address_string(), fmt % args))

    def _files(self):
        out = []
        for f in sorted(os.listdir(ROOT)):
            p = os.path.join(ROOT, f)
            if os.path.isfile(p) and NAME.match(f) and not f.endswith(".html"):
                out.append((f, os.path.getsize(p)))
        return out

    def do_HEAD(self):
        self._serve(head_only=True)

    def do_GET(self):
        path = self.path.split("?")[0]
        if path in ("/", "/index.html"):
            return self._index()
        self._serve()

    def _index(self):
        rows = []
        for f, size in self._files():
            rows.append(
                f'<li><a href="/{html.escape(f)}">{html.escape(f)}</a>'
                f'<span>{human(size)}</span></li>'
            )
        body = f"""<!doctype html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Anything OS - download</title>
<style>
  :root {{ color-scheme: dark; }}
  body {{ margin:0; min-height:100vh; display:grid; place-items:center;
         font:16px/1.5 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;
         background:#0b1220; color:#e8eefc; }}
  .card {{ width:min(620px,92vw); padding:32px 34px; border-radius:22px;
          background:rgba(255,255,255,.07);
          border:1px solid rgba(255,255,255,.14);
          box-shadow:0 30px 70px rgba(0,0,0,.45), inset 0 1px 0 rgba(255,255,255,.22); }}
  h1 {{ margin:0 0 4px; font-size:22px; letter-spacing:-.01em; }}
  p {{ margin:0 0 22px; color:#9fb0cd; font-size:14px; }}
  ul {{ list-style:none; margin:0; padding:0; }}
  li {{ display:flex; justify-content:space-between; align-items:center;
       padding:13px 16px; margin-bottom:8px; border-radius:13px;
       background:rgba(255,255,255,.06); border:1px solid rgba(255,255,255,.09); }}
  li a {{ color:#eaf2ff; text-decoration:none; font-weight:600; }}
  li a:hover {{ text-decoration:underline; }}
  li span {{ color:#93a5c3; font-size:13px; }}
  .note {{ margin-top:18px; font-size:12.5px; color:#7e8fae; }}
</style></head>
<body><div class="card">
<h1>Anything OS</h1>
<p>Live image. Write it to a USB stick, then boot from it.</p>
<ul>{"".join(rows) or "<li>No image here yet</li>"}</ul>
<div class="note">Hybrid BIOS + UEFI. Write with <code>dd</code> or balenaEtcher.</div>
</div></body></html>"""
        data = body.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _serve(self, head_only=False):
        name = self.path.split("?")[0].lstrip("/")
        if not name or not NAME.match(name):
            return self._err(400, "Bad request")
        path = os.path.join(ROOT, name)
        if not os.path.isfile(path):
            return self._err(404, "Not found")

        size = os.path.getsize(path)
        start, end = 0, size - 1
        rng = self.headers.get("Range")
        partial = False

        if rng:
            m = re.match(r"bytes=(\d*)-(\d*)$", rng.strip())
            if not m:
                return self._err(400, "Bad range")
            a, b = m.group(1), m.group(2)
            if a:
                start = int(a)
                end = int(b) if b else size - 1
            elif b:
                # suffix form: last N bytes
                start = max(0, size - int(b))
            if start > end or start >= size:
                self.send_response(416)
                self.send_header("Content-Range", f"bytes */{size}")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            end = min(end, size - 1)
            partial = True

        length = end - start + 1
        self.send_response(206 if partial else 200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(length))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Disposition", f'attachment; filename="{name}"')
        if partial:
            self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
        self.end_headers()
        if head_only:
            return

        with open(path, "rb") as f:
            f.seek(start)
            left = length
            while left > 0:
                chunk = f.read(min(256 * 1024, left))
                if not chunk:
                    break
                try:
                    self.wfile.write(chunk)
                except (BrokenPipeError, ConnectionResetError):
                    return
                left -= len(chunk)

    def _err(self, code, msg):
        data = msg.encode()
        self.send_response(code)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


if __name__ == "__main__":
    os.chdir(ROOT)
    srv = ThreadingHTTPServer(("0.0.0.0", PORT), Handler)
    print(f"serving {ROOT} on 0.0.0.0:{PORT}", flush=True)
    for f, s in Handler._files(None):
        print(f"  {f}  {human(s)}", flush=True)
    srv.serve_forever()
