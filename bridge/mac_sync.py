#!/usr/bin/env python3
"""Mac Companion Sync Daemon for SKALA Watch Ultra.

Reads live decrypted SKALA Messenger Native chats & recent messages (read-only)
and pushes the top 6 active chats to https://ai.skala.chat/watch/sync every 5s.
"""
import hashlib
import json
import os
import sqlite3
import time
import urllib.request
from pathlib import Path

BASE_DIR = Path.home() / "Library/Application Support/SKALA/SKALA Messenger Native"
CHATS_JSON = BASE_DIR / "chats.json"
HISTORY_DB = BASE_DIR / "history.db"
SYNC_URL = os.environ.get("SKALA_WATCH_SYNC_URL", "https://ai.skala.chat/watch/sync")
SYNC_TOKEN = os.environ.get("SKALA_WATCH_SYNC_TOKEN", "skala-watch-sync-20261202")


def clean_str(s: str, max_len: int = 80) -> str:
    if not s:
        return ""
    # Strip non-BMP emoji (LVGL SF Compact font supports Latin + Cyrillic BMP only)
    s = "".join(ch for ch in str(s) if ord(ch) <= 0xFFFF)
    s = " ".join(s.replace('"', "'").replace("\\", "/").split())
    return s[:max_len]


def collect_snapshot():
    if not CHATS_JSON.exists():
        return None
    raw = json.loads(CHATS_JSON.read_text(encoding="utf-8"))
    if not isinstance(raw, list):
        return None

    # Sort by last_at descending, skip saved/empty chats without a name
    valid = [c for c in raw if isinstance(c, dict) and c.get("name") and c.get("id")]
    valid.sort(key=lambda c: int(c.get("last_at") or 0), reverse=True)
    top = valid[:6]

    chats_out = []
    messages_out = {}

    con = None
    if HISTORY_DB.exists():
        con = sqlite3.connect(f"file:{HISTORY_DB}?mode=ro", uri=True, timeout=2.0)

    try:
        for c in top:
            cid = str(c["id"])
            name = clean_str(c.get("name", ""), 32)
            last_txt = clean_str(c.get("last_text", ""), 64)
            if not last_txt and c.get("last_media"):
                last_txt = "[Медиа]"
            if c.get("last_outgoing") and last_txt:
                last_txt = "Вы: " + last_txt
            chats_out.append({"id": cid, "name": name, "preview": last_txt or "..."})

            msgs = []
            if con:
                rows = con.execute(
                    "SELECT body, outgoing, at, media FROM messages "
                    "WHERE chat = ? AND deleted = 0 ORDER BY at DESC LIMIT 8",
                    (cid,),
                ).fetchall()
                for body, out, at_ts, media in reversed(rows):
                    t = clean_str(body, 140)
                    if not t and media:
                        t = "[Медиа]"
                    if t:
                        msgs.append({"text": t, "out": bool(out), "ts": int(at_ts or 0)})
            if not msgs and last_txt:
                msgs.append({"text": last_txt, "out": bool(c.get("last_outgoing")), "ts": int(c.get("last_at") or 0)})
            messages_out[cid] = msgs
    finally:
        if con:
            con.close()

    return {"chats": chats_out, "messages": messages_out}


def push_snapshot(payload):
    data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(
        SYNC_URL,
        data=data,
        headers={
            "Content-Type": "application/json",
            "Authorization": f"Bearer {SYNC_TOKEN}",
        },
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=8) as resp:
        return resp.status


def main():
    last_hash = ""
    while True:
        try:
            snap = collect_snapshot()
            if snap and snap["chats"]:
                h = hashlib.sha256(json.dumps(snap, sort_keys=True, ensure_ascii=False).encode()).hexdigest()
                if h != last_hash:
                    st = push_snapshot(snap)
                    if 200 <= st < 300:
                        last_hash = h
                        print(f"[sync] pushed {len(snap['chats'])} chats OK", flush=True)
        except Exception as e:
            print(f"[sync] err: {e}", flush=True)
        time.sleep(5)


if __name__ == "__main__":
    main()
