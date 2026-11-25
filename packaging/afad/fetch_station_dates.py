#!/usr/bin/env python3
"""Operating dates of the stations the application ships.

AFAD's station page (https://deprem.afad.gov.tr/stations) shows, per station,
the date it was opened and the date it was closed. This asks the services
behind that page for the stations of stations.csv and writes the dates beside
it. The services are not a published interface: they may change.

usage: fetch_station_dates.py stations.csv station_dates.csv [pause_seconds]

One request per station, `pause_seconds` apart (default 1.5), so a full run
takes about half an hour. Answers are kept in <out>.cache.jsonl as they
arrive; a run that is started again asks only for what is missing.

Output: network,code,opened,closed,sensor (dates as YYYY-MM-DD, UTC; closed
is empty for a station still operating; a station AFAD lists twice has two
rows), sorted, plus station_dates.csv.provenance.json. Standard library
only. Exits nonzero when nothing is written or a station could not be asked.
"""
import csv
import datetime
import hashlib
import http.cookiejar
import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request

BASE = "https://deprem.afad.gov.tr/"
AGENT = "Mozilla/5.0"
SEARCH = {
    "networks": [], "sensorTypes": [], "stationCode": "", "stationStatuses": [],
    "stationStartTime": None, "stationEndTime": None, "provinces": [],
    "districts": [], "minLatitude": None, "minLongitude": None,
    "maxLatitude": None, "maxLongitude": None, "centerLatitude": None,
    "centerLongitude": None, "radius": None, "circleFilter": False,
}
# A station still operating carries a closing date far in the future.
OPEN_FROM_YEAR = 2100


def norm(code: str) -> str:
    """The page writes three-digit codes with a leading zero."""
    return "0" + code if re.fullmatch(r"\d{3}", code) else code


class Site:
    def __init__(self):
        self.opener = urllib.request.build_opener(
            urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
        self.start()

    def start(self):
        req = urllib.request.Request(
            BASE + "Session/Init",
            headers={"User-Agent": AGENT, "Accept": "application/json"})
        self.opener.open(req, timeout=60).read()

    def post(self, path, body):
        data = json.dumps(body).encode()
        why = ""
        for attempt in range(4):
            req = urllib.request.Request(
                BASE + path, data=data, method="POST",
                headers={"User-Agent": AGENT, "Accept": "application/json",
                         "Content-Type": "application/json"})
            try:
                return json.loads(self.opener.open(req, timeout=90).read())
            except urllib.error.HTTPError as e:
                why = "HTTP %d" % e.code
                if e.code == 401:
                    self.start()
            except (urllib.error.URLError, TimeoutError, ValueError) as e:
                why = str(e)
            print("  %s: %s, trying again" % (path, why), flush=True)
            time.sleep(5 * (attempt + 1))
        raise RuntimeError("%s: %s" % (path, why))


def day(text):
    """'2008-06-13T00:00:00' -> '2008-06-13'; None or far future -> ''."""
    if not text:
        return ""
    d = str(text)[:10]
    if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", d):
        return ""
    return "" if int(d[:4]) >= OPEN_FROM_YEAR else d


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def main(argv):
    if len(argv) not in (3, 4):
        print(__doc__, file=sys.stderr)
        return 2
    src, out = argv[1], argv[2]
    pause = float(argv[3]) if len(argv) == 4 else 1.5
    cache_path = out + ".cache.jsonl"
    with open(src, encoding="utf-8", newline="") as f:
        ours = {(r["network"], norm(r["code"])): r["code"]
                for r in csv.DictReader(f)}

    site = Site()
    listed = site.post("Station/GetStations", SEARCH)["stations"]
    wanted = [s for s in listed if (s["fdsn"], norm(s["code"])) in ours]
    print("AFAD lists %d stations; %d records are of the %d shipped"
          % (len(listed), len(wanted), len(ours)), flush=True)

    cache = {}
    if os.path.exists(cache_path):
        with open(cache_path, encoding="utf-8") as f:
            for line in f:
                if line.strip():
                    d = json.loads(line)
                    cache[d["id"]] = d
    failed = []
    with open(cache_path, "a", encoding="utf-8") as keep:
        todo = [s for s in wanted if s["id"] not in cache]
        began = time.time()
        for i, s in enumerate(todo):
            try:
                d = site.post("Station/GetStationDetailFromId", s["id"])
                if not isinstance(d, dict) or d.get("id") != s["id"]:
                    raise RuntimeError("unexpected answer")
            except RuntimeError as e:
                failed.append(s["code"])
                print("FAILED %s.%s: %s" % (s["fdsn"], s["code"], e), flush=True)
                if len(failed) >= 10:
                    print("ten stations failed: stopping", flush=True)
                    return 1
                continue
            cache[s["id"]] = d
            keep.write(json.dumps(d, ensure_ascii=False) + "\n")
            keep.flush()
            left = (len(todo) - i - 1) * (time.time() - began) / (i + 1)
            print("[%d/%d] %s.%s %s .. %s  (about %d min left)"
                  % (i + 1, len(todo), s["fdsn"], s["code"],
                     day(d.get("startDate")) or "?",
                     day(d.get("stopDate")) or "open", left // 60), flush=True)
            time.sleep(pause)

    rows = set()
    for s in wanted:
        d = cache.get(s["id"])
        if not d:
            continue
        opened, closed = day(d.get("startDate")), day(d.get("stopDate"))
        if not opened and not closed:
            continue
        rows.add((s["fdsn"], ours[(s["fdsn"], norm(s["code"]))], opened, closed,
                  (d.get("sensorTypeEng") or "").strip()))
    if not rows:
        print("no dates: nothing written", file=sys.stderr)
        return 1
    tmp = out + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["network", "code", "opened", "closed", "sensor"])
        w.writerows(sorted(rows))
    os.replace(tmp, out)

    here = os.path.dirname(os.path.abspath(__file__))
    try:
        commit = subprocess.run(
            ["git", "-C", here, "rev-parse", "HEAD"], capture_output=True,
            text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        commit = ""
    with open(out + ".provenance.json", "w", encoding="utf-8") as f:
        json.dump({
            "written": datetime.datetime.now(datetime.timezone.utc)
            .strftime("%Y-%m-%dT%H:%M:%SZ"),
            "argv": argv,
            "pause_seconds": pause,
            "commit": commit,
            "python": sys.version.split()[0],
            "source": BASE + "stations",
            "services": ["Session/Init", "Station/GetStations",
                         "Station/GetStationDetailFromId"],
            "input": {"path": os.path.basename(src), "sha256": sha256(src)},
            "afad_stations_listed": len(listed),
            "shipped_stations": len(ours),
            "records_asked": len(wanted),
            "rows_written": len(rows),
            "stations_with_dates": len({(r[0], r[1]) for r in rows}),
            "failed": failed,
            "output_sha256": sha256(out),
        }, f, indent=2)
        f.write("\n")
    print("wrote %d rows for %d stations to %s"
          % (len(rows), len({(r[0], r[1]) for r in rows}), out), flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
