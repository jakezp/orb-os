"""Install a .orb theme bundle onto an Orb over WiFi, the way its /install page does.

    python3 tools/install_orb.py <orb-ip> <theme.orb>

Writing to the Orb needs a web session: the script asks the Orb to show a one-time code on
its screen, and you type that code here.
"""
import struct, sys, time, urllib.parse, urllib.request, uuid

def parse(buf):
    if buf[:8] != b"ORBTHM01": raise SystemExit("not an Orb theme file")
    at = 8
    (sl,) = struct.unpack_from("<H", buf, at); at += 2
    slug = buf[at:at+sl].decode(); at += sl
    (n,) = struct.unpack_from("<H", buf, at); at += 2
    items = []
    for _ in range(n):
        (nl,) = struct.unpack_from("<H", buf, at); at += 2
        name = buf[at:at+nl].decode(); at += nl
        (dl,) = struct.unpack_from("<I", buf, at); at += 4
        items.append((name, buf[at:at+dl])); at += dl
    items.sort(key=lambda it: it[0] == "_installed")   # marker last
    return slug, items

def sign_in(host):
    urllib.request.urlopen(urllib.request.Request(f"http://{host}/auth/code", data=b"", method="POST"), timeout=10).read()
    code = input("Code shown on the Orb: ").replace(" ", "")
    body = urllib.parse.urlencode({"code": code, "format": "token"}).encode()
    req = urllib.request.Request(f"http://{host}/auth/login", data=body, method="POST")
    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *a, **k): return None
    try:
        with urllib.request.build_opener(NoRedirect).open(req, timeout=10) as r:
            token = r.read().decode().strip()
    except urllib.error.HTTPError:
        raise SystemExit("That code did not match. Run the script again for a new one.")
    if len(token) != 32: raise SystemExit("The Orb did not return a session.")
    return token

SESSION = None

def put(host, path, name, data):
    b = uuid.uuid4().hex
    body = (f"--{b}\r\nContent-Disposition: form-data; name=\"f\"; filename=\"{name}\"\r\n"
            "Content-Type: application/octet-stream\r\n\r\n").encode() + data + f"\r\n--{b}--\r\n".encode()
    req = urllib.request.Request(f"http://{host}/sdput?path={urllib.parse.quote(path)}", data=body,
                                 method="POST", headers={"Content-Type": f"multipart/form-data; boundary={b}", "X-Orb-Session": SESSION})
    try:
        with urllib.request.urlopen(req, timeout=120) as r: return r.status
    except urllib.error.HTTPError as e: return e.code

host, file = sys.argv[1], sys.argv[2]
slug, items = parse(open(file, "rb").read())
SESSION = sign_in(host)
print(f"slug {slug}, {len(items)} files, {sum(len(d) for _, d in items)} bytes")
t0 = time.time()
for i, (name, data) in enumerate(items, 1):
    st = put(host, f"/themes/{slug}/{name}", name, data)
    print(f"{i}/{len(items)} {st} {len(data):>8}  {name}", flush=True)
    if st != 200: raise SystemExit(f"FAILED on {name}")
urllib.request.urlopen(urllib.request.Request(f"http://{host}/installed", data=b"", method="POST", headers={"X-Orb-Session": SESSION}), timeout=10).read()
print(f"done in {time.time()-t0:.1f}s")
