#!/usr/bin/env python3
"""
Pocket Radio OS — Public Radio Stream Discovery & Verification Tool
Queries Radio Browser API (or probes provided URLs) and validates direct
non-HLS MP3 audio streams with timeout-bounded ffprobe.
"""
import json
import subprocess
import sys
import urllib.request
import urllib.parse

UA = "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"

def query_radio_browser(country_code: str, limit: int = 12):
    url = (
        f"https://de1.api.radio-browser.info/json/stations/search?"
        f"countrycode={urllib.parse.quote(country_code)}&codec=MP3&hidebroken=true"
        f"&order=votes&reverse=true&limit={limit}"
    )
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            data = json.loads(resp.read().decode("utf-8"))
            return [s for s in data if not s.get("hls", 0) and s.get("url_resolved")]
    except Exception as e:
        print(f"[WARN] Radio Browser query ({country_code}) failed: {e}", file=sys.stderr)
        return []

def probe_stream(url: str, timeout_sec: int = 15):
    cmd = [
        "ffprobe", "-v", "error",
        "-user_agent", UA,
        "-rw_timeout", str(timeout_sec * 1000000),
        "-show_entries", "stream=codec_name,sample_rate,channels,bit_rate",
        "-of", "json", url,
    ]
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_sec + 3)
        if proc.returncode != 0:
            return {"ok": False, "error": proc.stderr.strip()[:160]}
        info = json.loads(proc.stdout)
        streams = info.get("streams", [])
        if not streams:
            return {"ok": False, "error": "no audio streams"}
        st = streams[0]
        return {
            "ok": st.get("codec_name") == "mp3",
            "codec": st.get("codec_name", ""),
            "sample_rate": int(st.get("sample_rate", 0) or 0),
            "channels": int(st.get("channels", 0) or 0),
            "bit_rate": int(st.get("bit_rate", 0) or 0),
        }
    except subprocess.TimeoutExpired:
        return {"ok": False, "error": "timeout"}
    except Exception as e:
        return {"ok": False, "error": str(e)[:160]}

def main():
    candidates = []
    # Query JP, CN, and reliable international public MP3 streams
    for cc, lim in [("JP", 8), ("CN", 8)]:
        for s in query_radio_browser(cc, lim):
            candidates.append({
                "region": cc,
                "name": s.get("name", "").strip(),
                "url": s.get("url_resolved", "").strip(),
                "bitrate_meta": s.get("bitrate", 0),
            })
    # Also probe well-known public SomaFM MP3 streams (direct HTTPS/HTTP MP3, no DRM)
    candidates.extend([
        {"region": "INTL", "name": "SomaFM Groove Salad", "url": "https://ice1.somafm.com/groovesalad-128-mp3", "bitrate_meta": 128},
        {"region": "INTL", "name": "SomaFM Drone Zone", "url": "https://ice1.somafm.com/dronezone-128-mp3", "bitrate_meta": 128},
        {"region": "INTL", "name": "SomaFM Space Station", "url": "https://ice1.somafm.com/spacestation-128-mp3", "bitrate_meta": 128},
    ])

    results = []
    seen = set()
    passed_per_region = {"JP": 0, "CN": 0, "INTL": 0}
    for c in candidates:
        u = c["url"]
        if not u or u in seen:
            continue
        if passed_per_region.get(c["region"], 0) >= 2:
            continue
        seen.add(u)
        res = probe_stream(u, timeout_sec=12)
        entry = {**c, **res}
        results.append(entry)
        status = "PASS" if res.get("ok") else "FAIL"
        print(f"[{status}] ({c['region']}) {c['name'][:36]:36s} | {u[:72]} | {res}")
        if res.get("ok"):
            passed_per_region[c["region"]] = passed_per_region.get(c["region"], 0) + 1

    with open("/tmp/radio_probe_results.json", "w", encoding="utf-8") as f:
        json.dump(results, f, ensure_ascii=False, indent=2)
    print(f"Summary passed: {passed_per_region}")

if __name__ == "__main__":
    main()
