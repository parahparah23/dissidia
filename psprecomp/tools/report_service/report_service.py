#!/usr/bin/env python3
"""Issue report service for the game's "Report an issue" button.

The game POSTs one zip (logs, system info, optional memory dump, and report.json with the player's description) to
  POST <base>/v1/report      headers: X-Report-Time: <unix seconds>, X-Report-Sig: hex HMAC-SHA256(key, "<time>\n<sha256 hex of body>")
The service checks the signature, the size and the rate limits, stores the zip under a random name, creates a GitHub
issue (title + description + system info + a download link to the zip) with a token that never leaves this machine,
and answers {"ok": true, "issue_url": ..., "number": ...}. The game then opens issue_url in the browser.
  GET  <base>/f/<id>.zip     the stored zip (the link in the issue)
  GET  <base>/v1/ping        {"ok": true} (lets the game tell "service down" from "no network")

The pre-shared key ships inside the game, so it is not secret from a determined person; it keeps scanners and
drive-by spam out. The rate limits, size caps and disk cap are the real protection.

Config: JSON file (default ~/.config/dissidia-report/config.json, or $DISSIDIA_REPORT_CONFIG):
  {"github_token": "...", "repo": "owner/name", "keys": ["psk1", ...], "public_base": "https://host/dissidia-report",
   "store_dir": "~/dissidia-reports", "port": 8790, "labels": ["user-report"]}
Several keys may be listed so an old release keeps working after the key is rotated.
Contact info (report.json "contact": Discord name, save nickname) is private: it is removed from the zip that is stored and
linked publicly and kept in <store_dir>/contacts/<id>.json (dir 0700, files 0600, same 120 day retention). The GitHub issue
only says "Contact info: on file (report <id>)". Read it on the server with:  report_service.py contact <report id>
Kind "auto-desync" (report.json "kind", "desync": {build, mode, first_frame, first_field, fields, count, peers}): sent by the game by itself
after a lock-step match that went out of sync. Stored as <store_dir>/desync/<id>.zip (same retention) with an index line in
<store_dir>/desync/index.jsonl, NO GitHub issue; a Gotify message goes out instead. Config keys (optional; no Gotify without them):
  "gotify_url": "http://127.0.0.1:8080", "gotify_token": "<application token>"
Own rate limits (DESYNC_PER_IP_HOUR/DAY, DESYNC_ALL_DAY), apart from the normal ones.
Same build + same first field from the same IP within 10 minutes: stored, one Gotify. List: report_service.py desyncs [--since N]  (N = hours, default 48)
Kind "benchmark" (Settings > Graphics > Benchmark, sent only when the player agrees): one line in <store_dir>/benchmark/index.jsonl with the "system"
pairs of report.json (device, graphics chip, driver, version, mods, the numbers). No zip, no IP address, no GitHub issue; it shares the desync
reports' limits. List: report_service.py benchmarks
Runs on 127.0.0.1 behind Apache (ProxyPass), stdlib only.
"""
import hashlib, hmac, http.server, io, json, os, re, secrets, socketserver, sys, threading, time, urllib.request, zipfile

MAX_BODY = 25 * 1024 * 1024          # one report
MAX_STORE = 5 * 1024 * 1024 * 1024   # all stored reports; the oldest are deleted past this
KEEP_DAYS = 120
PER_IP_HOUR, PER_IP_DAY, ALL_DAY = 3, 10, 60
# Automatic desync reports (kind "auto-desync": stored, no issue) have their own, higher budget; neither kind uses up the other's.
DESYNC_PER_IP_HOUR, DESYNC_PER_IP_DAY, DESYNC_ALL_DAY = 15, 50, 300
CLOCK_SKEW = 15 * 60                 # a signature is valid this long around its time stamp
MAX_DESC, MAX_TITLE = 8000, 120

CFG = {}
LOCK = threading.Lock()
HITS = {}          # ip -> [times]
ALL_HITS = []
DESYNC_HITS = {}   # same, for auto-desync reports
DESYNC_ALL_HITS = []
SEEN_SIGS = {}     # sig -> time (replay guard)


def log(msg):
    sys.stderr.write(time.strftime("%Y-%m-%d %H:%M:%S ") + msg + "\n")
    sys.stderr.flush()


def load_cfg():
    p = os.environ.get("DISSIDIA_REPORT_CONFIG", os.path.expanduser("~/.config/dissidia-report/config.json"))
    with open(p) as f:
        c = json.load(f)
    c.setdefault("port", 8790)
    c.setdefault("labels", ["user-report"])
    c["store_dir"] = os.path.expanduser(c.get("store_dir", "~/dissidia-reports"))
    os.makedirs(c["store_dir"], exist_ok=True)
    for k in ("github_token", "repo", "keys", "public_base"):
        if not c.get(k):
            raise SystemExit("config: missing " + k)
    return c


def rate_ok(ip, desync=False):
    """Per-IP hourly/daily and global daily limits; automatic desync reports are counted apart (and may be more)."""
    per_hour, per_day, all_day = (DESYNC_PER_IP_HOUR, DESYNC_PER_IP_DAY, DESYNC_ALL_DAY) if desync else (PER_IP_HOUR, PER_IP_DAY, ALL_DAY)
    hits, all_hits = (DESYNC_HITS, DESYNC_ALL_HITS) if desync else (HITS, ALL_HITS)
    now = time.time()
    with LOCK:
        h = [t for t in hits.get(ip, []) if now - t < 86400]
        hits[ip] = h
        all_hits[:] = [t for t in all_hits if now - t < 86400]
        if sum(1 for t in h if now - t < 3600) >= per_hour or len(h) >= per_day or len(all_hits) >= all_day:
            return False
        h.append(now)
        all_hits.append(now)
        return True


def sig_ok(ts, sig, body):
    try:
        t = int(ts)
    except (TypeError, ValueError):
        return False
    now = time.time()
    if abs(now - t) > CLOCK_SKEW or not re.fullmatch(r"[0-9a-f]{64}", sig or ""):
        return False
    msg = ("%d\n%s" % (t, hashlib.sha256(body).hexdigest())).encode()
    good = any(hmac.compare_digest(hmac.new(k.encode(), msg, hashlib.sha256).hexdigest(), sig) for k in CFG["keys"])
    if not good:
        return False
    with LOCK:
        for s, st in list(SEEN_SIGS.items()):
            if now - st > 2 * CLOCK_SKEW:
                del SEEN_SIGS[s]
        if sig in SEEN_SIGS:
            return False
        SEEN_SIGS[sig] = now
    return True


def prune_store():
    d = CFG["store_dir"]
    files = sorted((os.path.getmtime(os.path.join(d, n)), os.path.getsize(os.path.join(d, n)), n)
                   for n in os.listdir(d) if n.endswith(".zip"))
    total = sum(s for _, s, _ in files)
    now = time.time()
    for mt, sz, n in files:
        if now - mt > KEEP_DAYS * 86400 or total > MAX_STORE:
            os.remove(os.path.join(d, n))
            total -= sz


def contacts_dir():
    d = os.path.join(CFG["store_dir"], "contacts")
    os.makedirs(d, mode=0o700, exist_ok=True)
    return d


def prune_contacts():
    d = contacts_dir()
    now = time.time()
    for n in os.listdir(d):
        if n.endswith(".json") and now - os.path.getmtime(os.path.join(d, n)) > KEEP_DAYS * 86400:
            os.remove(os.path.join(d, n))


def clean_contact(c):
    """The contact object as {key: short text}, only known keys, empty ones dropped."""
    if not isinstance(c, dict):
        return {}
    return {k: clean(c[k], 100).replace("\n", " ") for k in ("github", "discord", "save_nickname") if c.get(k)}


def store_contact(rid, c):
    p = os.path.join(contacts_dir(), rid + ".json")
    fd = os.open(p, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump(c, f, indent=1)


def strip_contact(body):
    """The zip without "contact" in report.json (for the public copy); the other entries are copied unchanged."""
    zi = zipfile.ZipFile(io.BytesIO(body))
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as zo:
        for i in zi.infolist():
            data = zi.read(i.filename)
            if i.filename == "report.json":
                j = json.loads(data.decode("utf-8", "replace"))
                j.pop("contact", None)
                data = json.dumps(j, indent=1).encode()
            zo.writestr(i, data, compress_type=i.compress_type)
    return out.getvalue()


DESYNC_DEDUPE = 600
DESYNC_SEEN = {}   # (ip, build, first_field) -> time of the last Gotify


def desync_dir():
    d = os.path.join(CFG["store_dir"], "desync")
    os.makedirs(d, exist_ok=True)
    return d


def gotify(title, message, priority=5):
    """Posts to the local Gotify (config gotify_url + gotify_token); False when not configured or failed."""
    if not CFG.get("gotify_url") or not CFG.get("gotify_token"):
        return False
    data = json.dumps({"title": title, "message": message, "priority": priority}).encode()
    req = urllib.request.Request(CFG["gotify_url"].rstrip("/") + "/message", data=data, method="POST", headers={
        "X-Gotify-Key": CFG["gotify_token"], "Content-Type": "application/json", "User-Agent": "dissidia-report-service"})
    try:
        urllib.request.urlopen(req, timeout=10).read()
        return True
    except Exception as e:
        log("gotify: %s" % e)
        return False


def handle_desync(r, rid, ip, body):
    """Stores an auto-desync zip (no issue) and notifies once per (ip, build, first field) per 10 minutes."""
    d = r.get("desync") if isinstance(r.get("desync"), dict) else {}
    info = {k: clean(d.get(k, ""), 200).replace("\n", " ") for k in ("build", "mode", "first_frame", "first_field", "fields", "count", "peers")}
    with open(os.path.join(desync_dir(), rid + ".zip"), "wb") as f:
        f.write(body)
    now = time.time()
    with open(os.path.join(desync_dir(), "index.jsonl"), "a") as f:
        f.write(json.dumps(dict(info, id=rid, time=int(now))) + "\n")
    key = (ip, info["build"], info["first_field"])
    with LOCK:
        for k, t in list(DESYNC_SEEN.items()):
            if now - t > DESYNC_DEDUPE:
                del DESYNC_SEEN[k]
        dup = key in DESYNC_SEEN
        if not dup:
            DESYNC_SEEN[key] = now
    if not dup:
        gotify("Dissidia desync log", "build %s, mode %s, first frame %s, fields %s (%s differ)\nreport %s\n%s" % (
            info["build"], info["mode"], info["first_frame"], info["first_field"] or info["fields"] or "?", info["count"] or "?", rid,
            os.path.join(desync_dir(), rid + ".zip")), 5)
    return dup


def prune_desync():
    d = desync_dir()
    now = time.time()
    for n in os.listdir(d):
        if n.endswith(".zip") and now - os.path.getmtime(os.path.join(d, n)) > KEEP_DAYS * 86400:
            os.remove(os.path.join(d, n))


def list_desyncs(hours):
    p = os.path.join(desync_dir(), "index.jsonl")
    if not os.path.isfile(p):
        return
    for line in open(p):
        try:
            e = json.loads(line)
        except ValueError:
            continue
        if time.time() - e.get("time", 0) <= hours * 3600:
            print("%s  %s  build %s  mode %s  frame %s  %s  (%s)" % (time.strftime("%m-%d %H:%M", time.localtime(e["time"])), e["id"],
                  e.get("build"), e.get("mode"), e.get("first_frame"), e.get("first_field") or e.get("fields"), e.get("count")))


def benchmark_index():
    d = os.path.join(CFG["store_dir"], "benchmark")
    os.makedirs(d, exist_ok=True)
    return os.path.join(d, "index.jsonl")


def handle_benchmark(r):
    s = r.get("system") if isinstance(r.get("system"), dict) else {}
    line = json.dumps({"time": int(time.time()), "system": {clean(k, 40): clean(v, 200).replace("\n", " ") for k, v in list(s.items())[:40]}})
    with LOCK, open(benchmark_index(), "a") as f:
        f.write(line + "\n")


def list_benchmarks():
    if not os.path.isfile(benchmark_index()):
        return
    for line in open(benchmark_index()):
        try:
            e = json.loads(line)
        except ValueError:
            continue
        s = e["system"]
        print("%s  %s  %s  %s  stage %s  at most %s fps" % (time.strftime("%Y-%m-%d %H:%M", time.localtime(e["time"])), s.get("version"), s.get("device_model"), s.get("gpu"), s.get("stage"), s.get("most_fps")))
        for q in ("low", "medium", "high", "ultra"):
            print("    %-7s %s" % (q, s.get(q, "skipped")))
        print("    advice  %s" % s.get("advice"))


def clean(s, n):
    s = "".join(ch for ch in str(s) if ch == "\n" or ch == "\t" or ord(ch) >= 32)[:n]
    return s.replace("@", "@​")   # no mentions / pings from player text


def read_report(body):
    """The zip must be a real zip with report.json; returns its dict."""
    z = zipfile.ZipFile(io.BytesIO(body))
    if sum(i.file_size for i in z.infolist()) > 400 * 1024 * 1024:   # zip bomb guard
        raise ValueError("too big unpacked")
    r = json.loads(z.read("report.json").decode("utf-8", "replace"))
    if not isinstance(r, dict):
        raise ValueError("report.json is not an object")
    r["_files"] = [(i.filename, i.file_size) for i in z.infolist()][:60]
    return r


def make_issue(r, link):
    desc = clean(r.get("description", ""), MAX_DESC).strip() or "(no description)"
    title = clean(r.get("title", ""), MAX_TITLE).strip() or clean(desc.splitlines()[0], 80)
    info = r.get("system", {}) if isinstance(r.get("system"), dict) else {}
    lines = ["**Player's description**", "", "\n".join("> " + l for l in desc.splitlines()), ""]
    if clean_contact(r.get("contact")):   # the contact itself is private (see the docstring): the issue only says it exists
        lines += ["**Contact info**: on file (report %s)" % link.rsplit("/", 1)[-1].split(".")[0], ""]
    lines += ["**System**", ""]
    for k, v in list(info.items())[:40]:
        lines.append("- %s: `%s`" % (clean(k, 40), clean(v, 200).replace("`", "'")))
    lines += ["", "**Logs and data**: [%s](%s) (zip, kept %d days)" % (link.rsplit("/", 1)[-1], link, KEEP_DAYS), "",
              "<details><summary>Files in the zip</summary>", ""]
    lines += ["- `%s` (%d KB)" % (clean(n, 120).replace("`", "'"), s // 1024) for n, s in r["_files"]]
    lines += ["", "</details>", "", "_Sent from the %s's Report an issue button._" % ("installer" if info.get("product") == "installer" else "game")]
    data = json.dumps({"title": "[Report] " + title, "body": "\n".join(lines), "labels": CFG["labels"]}).encode()
    req = urllib.request.Request("https://api.github.com/repos/%s/issues" % CFG["repo"], data=data, method="POST", headers={
        "Authorization": "Bearer " + CFG["github_token"], "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28", "Content-Type": "application/json", "User-Agent": "dissidia-report-service"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        j = json.load(resp)
    return j["html_url"], j["number"]


class H(http.server.BaseHTTPRequestHandler):
    server_version = "dissidia-report/1"

    def ip(self):
        xff = self.headers.get("X-Forwarded-For", "")
        return xff.split(",")[-1].strip() if xff else self.client_address[0]

    def reply(self, code, obj=None, body=None, ctype="application/json"):
        b = body if body is not None else json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def log_message(self, fmt, *a):
        log("%s %s" % (self.ip(), fmt % a))

    def do_GET(self):
        p = self.path.split("?", 1)[0]
        if p.endswith("/v1/ping"):
            return self.reply(200, {"ok": True})
        m = re.search(r"/f/([0-9a-f]{32}\.zip)$", p)
        if m and os.path.isfile(os.path.join(CFG["store_dir"], m.group(1))):
            with open(os.path.join(CFG["store_dir"], m.group(1)), "rb") as f:
                return self.reply(200, body=f.read(), ctype="application/zip")
        self.reply(404, {"ok": False, "error": "not found"})

    def do_POST(self):
        if not self.path.split("?", 1)[0].endswith("/v1/report"):
            return self.reply(404, {"ok": False, "error": "not found"})
        try:
            n = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            n = 0
        if n <= 0 or n > MAX_BODY:
            return self.reply(413, {"ok": False, "error": "the report is too big (max %d MB)" % (MAX_BODY >> 20)})
        body = self.rfile.read(n)
        if not sig_ok(self.headers.get("X-Report-Time"), self.headers.get("X-Report-Sig"), body):
            return self.reply(403, {"ok": False, "error": "bad signature or clock (check the device's date and time)"})
        try:
            r = read_report(body)
        except Exception as e:
            return self.reply(400, {"ok": False, "error": "not a valid report zip (%s)" % e.__class__.__name__})
        if not rate_ok(self.ip(), r.get("kind") in ("auto-desync", "benchmark")):
            return self.reply(429, {"ok": False, "error": "too many reports from here, please try again later"})
        if r.get("kind") == "benchmark":
            try:
                handle_benchmark(r)
            except OSError as e:
                log("benchmark: %s" % e)
                return self.reply(500, {"ok": False, "error": "could not store the results"})
            log("benchmark stored (%d bytes)" % n)
            return self.reply(200, {"ok": True, "stored": True})
        rid = secrets.token_hex(16)
        ct = clean_contact(r.get("contact"))
        try:
            if ct:
                store_contact(rid, ct)
                body = strip_contact(body)
            elif "contact" in r:
                body = strip_contact(body)
        except Exception as e:
            log("contact: %s" % e)
            return self.reply(500, {"ok": False, "error": "could not store the report"})
        if r.get("kind") == "auto-desync":
            try:
                dup = handle_desync(r, rid, self.ip(), body)
                prune_desync()
            except OSError as e:
                log("desync: %s" % e)
                return self.reply(500, {"ok": False, "error": "could not store the report"})
            log("auto-desync %s (%d bytes)%s" % (rid, n, " [duplicate, no notification]" if dup else ""))
            return self.reply(200, {"ok": True, "stored": True})
        with open(os.path.join(CFG["store_dir"], rid + ".zip"), "wb") as f:
            f.write(body)
        try:
            prune_store()
            prune_contacts()
        except OSError as e:
            log("prune: %s" % e)
        link = CFG["public_base"].rstrip("/") + "/f/" + rid + ".zip"
        try:
            url, num = make_issue(r, link)
        except Exception as e:
            log("github: %s" % e)
            return self.reply(502, {"ok": False, "error": "could not create the GitHub issue", "zip_url": link})
        log("report %s -> issue #%s (%d bytes)" % (rid, num, n))
        self.reply(200, {"ok": True, "issue_url": url, "number": num, "zip_url": link})


class S(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


if __name__ == "__main__":
    CFG.update(load_cfg())
    if len(sys.argv) >= 2 and sys.argv[1] == "contact":
        rid = sys.argv[2].strip().removesuffix(".zip") if len(sys.argv) > 2 else ""
        p = os.path.join(contacts_dir(), rid + ".json")
        if not re.fullmatch(r"[0-9a-f]{32}", rid) or not os.path.isfile(p):
            raise SystemExit("no contact info for report %r (none given, or older than %d days)" % (rid, KEEP_DAYS))
        sys.stdout.write(open(p).read() + "\n")
        raise SystemExit(0)
    if len(sys.argv) >= 2 and sys.argv[1] == "desyncs":
        h = float(sys.argv[3]) if len(sys.argv) > 3 and sys.argv[2] == "--since" else 48
        list_desyncs(h)
        raise SystemExit(0)
    if len(sys.argv) >= 2 and sys.argv[1] == "benchmarks":
        list_benchmarks()
        raise SystemExit(0)
    log("listening on 127.0.0.1:%d, repo %s" % (CFG["port"], CFG["repo"]))
    S(("127.0.0.1", CFG["port"]), H).serve_forever()
