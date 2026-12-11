#!/usr/bin/env python3
"""WebDAV checks for the Calypso. calypso_dav_check.py HOST [quick]"""
import hashlib, http.client, os, sys, threading, time, urllib.parse
import xml.etree.ElementTree as ET

HOST = sys.argv[1]
QUICK = len(sys.argv) > 2
T = "/DAVT"
fails = 0
checks = 0

def conn():
    return http.client.HTTPConnection(HOST, 80, timeout=60)

C = conn()

def rq(method, path, body=None, headers=None, c=None, chunked=False):
    global C
    c = c or C
    h = dict(headers or {})
    for attempt in (0, 1):
        try:
            if chunked:
                c.request(method, path, body=iter([body[i:i + 5000] for i in range(0, len(body), 5000)]), headers=h, encode_chunked=True)
            else:
                c.request(method, path, body=body, headers=h)
            r = c.getresponse()
            data = r.read()
            return r.status, dict((k.lower(), v) for k, v in r.getheaders()), data
        except (http.client.HTTPException, OSError) as e:
            c.close()
            if attempt or c is not C:
                return 0, {}, repr(e).encode()
            C = c = conn()

def ok(cond, what):
    global fails, checks
    checks += 1
    if not cond:
        fails += 1
        print("FAIL", what)

def st(method, path, want, **kw):
    s, h, d = rq(method, path, **kw)
    ok(s == want, "%s %s: %s, want %s %s" % (method, path, s, want, d[:80]))
    return s, h, d

def q(name):
    return urllib.parse.quote(name)

def blob(n, seed=1):
    out = bytearray()
    i = 0
    while len(out) < n:
        out += hashlib.sha256(b"%d-%d" % (seed, i)).digest()
        i += 1
    return bytes(out[:n])

def hrefs(xml):
    root = ET.fromstring(xml)
    out = {}
    for r in root.findall("{DAV:}response"):
        href = urllib.parse.unquote(r.find("{DAV:}href").text)
        prop = r.find("{DAV:}propstat/{DAV:}prop")
        out[href] = prop
    return out

t0 = time.time()
rq("DELETE", T)
s, h, d = st("OPTIONS", "/", 200)
ok("1" in h.get("dav", "") and "PROPFIND" in h.get("allow", ""), "OPTIONS headers %s" % h)

st("MKCOL", T, 201)
st("MKCOL", T, 405)
st("MKCOL", T + "/a/b", 409)
st("MKCOL", T + "/x", 415, body=b"<x/>")

a = blob(70000)
st("PUT", T + "/a.bin", 201, body=a)
st("PUT", T + "/a.bin", 204, body=a)
s, h, d = st("GET", T + "/a.bin", 200)
ok(d == a and h.get("content-length") == "70000" and "etag" in h and "last-modified" in h, "GET body/headers %s" % h)
s, h, d = st("HEAD", T + "/a.bin", 200)
ok(h.get("content-length") == "70000" and d == b"", "HEAD length %s" % h)
for rng, want in (("bytes=10-19", a[10:20]), ("bytes=69990-", a[69990:]), ("bytes=-7", a[-7:]), ("bytes=0-0", a[:1]), ("bytes=100-999999", a[100:])):
    s, h, d = st("GET", T + "/a.bin", 206, headers={"Range": rng})
    ok(d == want and "content-range" in h, "range %s" % rng)
st("GET", T + "/a.bin", 416, headers={"Range": "bytes=70000-"})
st("GET", T + "/none.bin", 404)
st("HEAD", T + "/none.bin", 404)
st("PUT", T + "/nodir/a.bin", 409, body=b"x")
st("PUT", T, 405, body=b"x")
st("PUT", T + "/empty.bin", 201, body=b"")
s, h, d = st("GET", T + "/empty.bin", 200)
ok(d == b"", "empty file")

# chunked upload, then the same connection again
c = blob(300000, 2)
st("PUT", T + "/chunked.bin", 201, body=c, chunked=True)
s, h, d = st("GET", T + "/chunked.bin", 200)
ok(d == c, "chunked upload content (%d bytes)" % len(d))
st("PUT", T + "/chunked0.bin", 201, body=b"", chunked=True)
st("PROPFIND", T + "/chunked0.bin", 207, headers={"Depth": "0"})

# names
names = ["with space.txt", "Zürich été.txt", "a&b'c #1.txt", "100%.txt", "semi;colon,plus+.txt"]
for n in names:
    st("PUT", T + "/" + q(n), 201, body=n.encode())
s, h, d = st("PROPFIND", T, 207, headers={"Depth": "1"}, body=b'<?xml version="1.0"?><propfind xmlns="DAV:"><allprop/></propfind>')
try:
    hr = hrefs(d)
except ET.ParseError as e:
    hr = {}
    ok(False, "PROPFIND XML: %s" % e)
for n in names:
    ok(T + "/" + n in hr, "listed: %r in %s" % (n, sorted(hr)[:12]))
    s, h, body = st("GET", T + "/" + q(n), 200)
    ok(body == n.encode(), "content of %r" % n)
ok(T + "/" in hr and hr[T + "/"].find("{DAV:}resourcetype/{DAV:}collection") is not None, "collection entry")
ok(T + "/" in hr and hr[T + "/"].find("{DAV:}quota-available-bytes") is not None, "quota")
p = hr.get(T + "/a.bin")
ok(p is not None and p.find("{DAV:}getcontentlength").text == "70000", "size in listing")
lm = p.find("{DAV:}getlastmodified").text if p is not None else ""
ok(lm[12:16] in (time.strftime("%Y"), str(int(time.strftime("%Y")) - 1)), "file time is now-ish: %s" % lm)
s, h, d = st("PROPFIND", T, 207, headers={"Depth": "0"})
ok(len(hrefs(d)) == 1, "depth 0")
st("PROPFIND", T + "/none", 404)
s, h, d = st("PROPPATCH", T + "/a.bin", 207, body=b'<?xml version="1.0"?><propertyupdate xmlns="DAV:"><set><prop><x xmlns="u:">1</x></prop></set></propertyupdate>')
ok(ET.fromstring(d) is not None, "PROPPATCH XML")
s, h, d = st("GET", T + "/", 200)
ok(b"a.bin" in d and b"<a href" in d, "directory page")

# locks
s, h, d = st("LOCK", T + "/locked.txt", 201, body=b'<?xml version="1.0"?><lockinfo xmlns="DAV:"><lockscope><exclusive/></lockscope><locktype><write/></locktype></lockinfo>')
tok = h.get("lock-token", "")
ok(tok.startswith("<opaquelocktoken:") and ET.fromstring(d).find(".//{DAV:}locktoken/{DAV:}href") is not None, "lock reply %s" % tok)
st("PUT", T + "/locked.txt", 204, body=b"locked", headers={"If": "(%s)" % tok})
s, h, d = st("LOCK", T + "/locked.txt", 200, headers={"If": "(%s)" % tok})
ok(h.get("lock-token") == tok, "lock refresh keeps the token")
st("UNLOCK", T + "/locked.txt", 204, headers={"Lock-Token": tok})
st("LOCK", T + "/nodir/x", 409)

# copy and move
dst = "http://%s%s" % (HOST, T)
st("COPY", T + "/a.bin", 201, headers={"Destination": dst + "/b.bin"})
st("COPY", T + "/a.bin", 412, headers={"Destination": dst + "/b.bin", "Overwrite": "F"})
st("COPY", T + "/empty.bin", 204, headers={"Destination": dst + "/b.bin"})
s, h, d = st("GET", T + "/b.bin", 200)
ok(d == b"", "copy overwrote")
st("COPY", T + "/a.bin", 204, headers={"Destination": T + "/b.bin"})
s, h, d = st("GET", T + "/b.bin", 200)
ok(d == a, "copy content")
st("MKCOL", T + "/d1", 201)
st("MKCOL", T + "/d1/sub", 201)
st("PUT", T + "/d1/f.txt", 201, body=b"f")
st("PUT", T + "/d1/sub/g.txt", 201, body=b"g")
st("COPY", T + "/d1", 201, headers={"Destination": dst + "/d2"})
s, h, d = st("GET", T + "/d2/sub/g.txt", 200)
ok(d == b"g", "deep copy")
st("COPY", T + "/d1", 403, headers={"Destination": dst + "/d1/inside"})
st("COPY", T + "/d1", 201, headers={"Destination": dst + "/d3", "Depth": "0"})
st("GET", T + "/d3/f.txt", 404)
st("MOVE", T + "/b.bin", 201, headers={"Destination": dst + "/" + q("moved ü.bin")})
st("GET", T + "/b.bin", 404)
s, h, d = st("GET", T + "/" + q("moved ü.bin"), 200)
ok(d == a, "move content")
st("MOVE", T + "/d2", 201, headers={"Destination": dst + "/d4/"})
st("GET", T + "/d4/sub/g.txt", 200)
st("MOVE", T + "/d4", 204, headers={"Destination": dst + "/d3"})
st("GET", T + "/d3/sub/g.txt", 200)
st("MOVE", T + "/d3", 409, headers={"Destination": dst + "/nodir/d"})
st("MOVE", T + "/none", 404, headers={"Destination": dst + "/x"})
st("MOVE", T + "/d3", 400)

# partial update
st("PATCH", T + "/a.bin", 204, body=b"TAIL", headers={"X-Update-Range": "append", "Content-Type": "application/x-sabredav-partialupdate"})
st("PATCH", T + "/a.bin", 204, body=b"HEAD", headers={"X-Update-Range": "bytes=0-3"})
s, h, d = st("GET", T + "/a.bin", 200)
ok(d == b"HEAD" + a[4:] + b"TAIL", "patch content")
st("PATCH", T + "/a.bin", 400, body=b"x")
st("PATCH", T + "/none", 404, body=b"x", headers={"X-Update-Range": "append"})

# refused
st("POST", T + "/a.bin", 405, body=b"x")
st("PUT", T + "/" + q("bad<name>.txt"), 403, body=b"x")
st("PROPFIND", T, 207, headers={"Depth": "0"}, body=b"<?xml version=\"1.0\"?><propfind xmlns=\"DAV:\"><allprop/></propfind>", chunked=True)
st("PUT", T + "/nodir/c.bin", 409, body=blob(20000), chunked=True)
st("GET", T + "/empty.bin", 200)
st("GET", T + "/%2e%2e/x", 400)
st("GET", T + "/" + "n" * 200, 400)
st("DELETE", "/", 403)
st("DELETE", T + "/none", 404)
st("DELETE", T + "/a.bin", 204)
st("GET", T + "/a.bin", 404)

if not QUICK:
    # many files, then four clients at once
    st("MKCOL", T + "/many", 201)
    for i in range(150):
        s, h, d = rq("PUT", T + "/many/f%03d.txt" % i, body=b"%d" % i)
        if s != 201:
            ok(False, "many: PUT %d -> %s" % (i, s))
            break
    s, h, d = st("PROPFIND", T + "/many", 207, headers={"Depth": "1"})
    ok(len(hrefs(d)) == 151, "150 files listed: %d" % len(hrefs(d)))

    big = blob(3000000, 3)
    t = time.time()
    st("PUT", T + "/big.bin", 201, body=big)
    up = time.time() - t
    t = time.time()
    s, h, d = st("GET", T + "/big.bin", 200)
    down = time.time() - t
    ok(d == big, "3 MB content")
    print("3 MB: up %.0f KB/s, down %.0f KB/s" % (3000 / up, 3000 / down))

    errs = []
    def worker(k):
        c = conn()
        data = blob(40000 + k, 10 + k)
        for i in range(12):
            name = "%s/w%d_%d.bin" % (T, k, i % 3)
            s, h, d = rq("PUT", name, body=data, c=c, chunked=(i % 2 == 1))
            if s not in (201, 204):
                errs.append(("PUT", name, s, d[:60]))
            s, h, d = rq("GET", name, c=c)
            if s != 200 or d != data:
                errs.append(("GET", name, s, len(d)))
            s, h, d = rq("PROPFIND", T, headers={"Depth": "1"}, c=c)
            if s != 207:
                errs.append(("PROPFIND", s))
            else:
                try:
                    ET.fromstring(d)
                except ET.ParseError as e:
                    errs.append(("XML", str(e)))
        c.close()
    th = [threading.Thread(target=worker, args=(k,)) for k in range(4)]
    for x in th: x.start()
    for x in th: x.join()
    ok(not errs, "parallel clients: %s" % errs[:5])

st("DELETE", T, 204)
st("PROPFIND", T, 404, headers={"Depth": "0"})
print("%d checks, %d failed, %.0f s" % (checks, fails, time.time() - t0))
sys.exit(1 if fails else 0)
