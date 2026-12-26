import hashlib, hmac, importlib.util, io, json, os, subprocess, sys, tempfile, threading, time, urllib.request, zipfile
binary, out = sys.argv[1], sys.argv[2]
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("report_service", os.path.join(here, "../../tools/report_service/report_service.py"))
rs = importlib.util.module_from_spec(spec); spec.loader.exec_module(rs)
key = open(os.path.join(here, "../src/report_key.h")).read().split('"')[-2]
store = os.path.join(out, "store"); os.makedirs(store, exist_ok=True)
rs.CFG.update({"github_token": "x", "repo": "x/y", "keys": [key], "public_base": "http://127.0.0.1:18791", "store_dir": store, "port": 18791, "labels": []})
made = []
def fake_issue(r, link):   # no GitHub
    made.append(r); return "https://example.invalid/issues/4242", 4242
_orig_make = rs.make_issue
rs.make_issue = fake_issue
cfgp = os.path.join(out, "cfg.json")
json.dump({"github_token": "x", "repo": "x/y", "keys": [key], "public_base": "http://x", "store_dir": store}, open(cfgp, "w"))
rs.PER_IP_HOUR = 10   # (the test posts more than 3 times)
gotified = []
rs.CFG.update({"gotify_url": "http://gotify.invalid", "gotify_token": "tok"})
_real_urlopen = urllib.request.urlopen
class _G:
    def read(s): return b"{}"
def _fake_urlopen(req, *a, **k):
    if getattr(req, "full_url", "").startswith("http://gotify.invalid"):
        assert req.headers.get("X-gotify-key") == "tok"
        gotified.append(json.loads(req.data)); return _G()
    return _real_urlopen(req, *a, **k)
urllib.request.urlopen = _fake_urlopen
srv = rs.S(("127.0.0.1", 18791), rs.H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
rc = subprocess.call([binary, "http://127.0.0.1:18791"])
assert rc == 0, "test_report failed"
zips = [f for f in os.listdir(store) if f.endswith(".zip")]
assert len(zips) == 1, zips
z = zipfile.ZipFile(os.path.join(store, zips[0]))
names = z.namelist(); print("zip entries:", names)
assert "report.json" in names and "last_run.log" in names and "ram.bin" in names and "settings.ini" in names and "crash-1.txt" in names
assert not any("cloud" in n for n in names)
rep = json.loads(z.read("report.json"))
assert rep["title"] == "Test title" and "badly" in rep["description"] and "alice" not in rep["description"], rep["description"]
assert rep["system"]["version"] == "test" and rep["system"]["resolution"] == "1280x720"
log = z.read("last_run.log").decode()
assert "alice" not in log and log.rstrip().endswith("end of log") and "earlier bytes left out" in log and len(log) < 8.1 * 1024 * 1024
assert "SECRET" not in z.read("settings.ini").decode()
ram = z.read("ram.bin"); assert len(ram) == 40 << 20
assert made and made[0]["title"] == "Test title"
assert "contact" not in rep, "contact must not be in the stored (public) zip"
assert b"Zidane" not in z.read("report.json") and "bob" not in json.dumps(rep)
assert made[0].get("contact") == {"discord": "bob#1 (42)", "save_nickname": "Zidane"}, made[0].get("contact")
rid = zips[0][:-4]
cp = os.path.join(store, "contacts", rid + ".json")
assert json.load(open(cp)) == made[0]["contact"] and oct(os.stat(cp).st_mode & 0o777) == "0o600" and oct(os.stat(os.path.dirname(cp)).st_mode & 0o777) == "0o700"
# the real issue body: says "on file" and never the names
import urllib.request as _ur
sent = []
class _R:
    def __enter__(s): return s
    def __exit__(s, *a): pass
    def read(s): return b'{"html_url": "u", "number": 1}'
_orig = _ur.urlopen
_ur.urlopen = lambda req, timeout=0: (sent.append(json.loads(req.data)), _R())[1]
rs.make_issue = _orig_make
_r = dict(made[0]); _r["_files"] = []
rs.make_issue(_r, "http://x/f/" + rid + ".zip")
_ur.urlopen = _orig
assert "Contact info**: on file (report %s)" % rid in sent[0]["body"], sent[0]["body"]
assert "Zidane" not in sent[0]["body"] and "bob" not in sent[0]["body"]
cli = subprocess.run([sys.executable, "-I", os.path.join(here, "../../tools/report_service/report_service.py"), "contact", rid], capture_output=True, text=True,
                     env=dict(os.environ, DISSIDIA_REPORT_CONFIG=cfgp))
assert cli.returncode == 0 and json.loads(cli.stdout) == made[0]["contact"], (cli.stdout, cli.stderr)
# independent signing check in python: wrong key -> 403, right key -> accepted by the same rule
def post(k, body, t=None):
    t = str(int(time.time()) if t is None else t)
    sig = hmac.new(k.encode(), (t + "\n" + hashlib.sha256(body).hexdigest()).encode(), hashlib.sha256).hexdigest()
    rq = urllib.request.Request("http://127.0.0.1:18791/v1/report", data=body, method="POST", headers={"X-Report-Time": t, "X-Report-Sig": sig})
    try: return urllib.request.urlopen(rq).status
    except urllib.error.HTTPError as e: return e.code
# automatic desync reports (sent by test_report): stored under desync/, no issue, one Gotify for the two equal ones
dz = os.path.join(store, "desync")
dzips = [f for f in os.listdir(dz) if f.endswith(".zip")]
assert len(dzips) == 2 and len(made) == 1, (dzips, len(made))
dr = json.loads(zipfile.ZipFile(os.path.join(dz, dzips[0])).read("report.json"))
assert dr["kind"] == "auto-desync" and dr["desync"]["first_frame"] == "321" and dr["desync"]["first_field"] == "fighter0.hp", dr
az = zipfile.ZipFile(os.path.join(dz, dzips[0]))
assert not set(az.namelist()) & {"ram.bin", "prev_run.log", "crash-1.txt"} and {"last_run.log", "setup.log", "settings.ini"} <= set(az.namelist()), az.namelist()
al = az.read("last_run.log").decode()   # the start of the log, the room before the last battle, the first and the last half of its 3 MB
assert al.startswith("[main] first line of the program\n") and al.endswith("end of log\n") and "alice" not in al
assert "[room] line 399 of the room before battle 3," in al and "[game] line 0 of battle 3," in al and "[game] line 32999 of battle 3," in al
assert "[game] line 0 of battle 2," not in al and al.count("bytes left out ...]") == 2 and all(l.startswith(("[", "end")) for l in al.splitlines()), al[:200]
assert len(al) < 1.2 * 1024 * 1024, len(al)
el = zipfile.ZipFile(os.path.join(tempfile.gettempdir(), "report_test_work", "edge.zip")).read("last_run.log").decode()   # the log's start and the battle touch: nothing between them is lost
assert el.splitlines()[:401] == ["[room] line %d, some more text to fill the line up to its end" % i for i in range(400)] + ["[NETSYNC] battle begins"], el[:300]
assert el.count("bytes left out ...]") == 1 and el.endswith("end of log\n") and len(el) < 1.2 * 1024 * 1024, len(el)
print("automatic report: %d bytes of log, zip %d bytes" % (len(al), os.path.getsize(os.path.join(dz, dzips[0]))))
idx = [json.loads(l) for l in open(os.path.join(dz, "index.jsonl"))]
assert len(idx) == 2 and idx[0]["build"] == "abc1234" and idx[0]["mode"] == "tag team"
assert len(gotified) == 1 and gotified[0]["title"] == "Dissidia desync log" and gotified[0]["priority"] == 5, gotified
assert "abc1234" in gotified[0]["message"] and "321" in gotified[0]["message"] and "fighter0.hp" in gotified[0]["message"] and idx[0]["id"] in gotified[0]["message"]
cli = subprocess.run([sys.executable, "-I", os.path.join(here, "../../tools/report_service/report_service.py"), "desyncs", "--since", "1"], capture_output=True, text=True,
                     env=dict(os.environ, DISSIDIA_REPORT_CONFIG=cfgp))
assert cli.returncode == 0 and idx[0]["id"] in cli.stdout and "fighter0.hp" in cli.stdout, (cli.stdout, cli.stderr)
assert post("wrong", b"zz") == 403
assert post(key, b"zz", int(time.time()) - 7200) == 403
print("report service test OK")
