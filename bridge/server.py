"""SKALA Watch Bridge — Lightweight HTTPS/JSON Bridge for SKALA Watch Ultra (ESP32-C6).

Run alongside SKALA Messenger / ai.skala.chat:
    pip install fastapi uvicorn
    SKALA_WATCH_TOKEN=secret uvicorn server:app --host 0.0.0.0 --port 8780
"""
import os
import time
from typing import Dict, List
from fastapi import FastAPI, Header, HTTPException
from pydantic import BaseModel

TOKEN = os.environ.get("SKALA_WATCH_TOKEN", "")
app = FastAPI(title="SKALA Watch Bridge")

CHATS: List[Dict] = [
    {"id": "office", "name": "Офис SKALA",     "preview": "Часы SKALA Ultra подключены!"},
    {"id": "dev",    "name": "Команда Dev",    "preview": "OTA v0.6 работает по воздуху"},
    {"id": "fleet",  "name": "Серверная 23/23","preview": "23/23 станций SKALA OS онлайн"},
]
MESSAGES: Dict[str, List[Dict]] = {
    "office": [{"text": "Часы SKALA Ultra подключены!", "out": False, "ts": int(time.time())}],
    "dev":    [{"text": "OTA v0.6 работает по воздуху", "out": False, "ts": int(time.time())}],
    "fleet":  [{"text": "23/23 станций SKALA OS онлайн", "out": False, "ts": int(time.time())}],
}

class SendReq(BaseModel):
    chat_id: str
    text: str

def check_auth(authorization: str | None):
    if TOKEN and authorization != f"Bearer {TOKEN}":
        raise HTTPException(status_code=401, detail="Unauthorized")

@app.get("/health")
def health():
    return {"ok": True, "service": "skala-watch-bridge"}

@app.get("/watch/chats")
def get_chats(limit: int = 6, authorization: str | None = Header(default=None)):
    check_auth(authorization)
    return {"chats": CHATS[:limit]}

@app.get("/watch/chat/{chat_id}")
def get_chat(chat_id: str, limit: int = 10, authorization: str | None = Header(default=None)):
    check_auth(authorization)
    return {"messages": MESSAGES.get(chat_id, [])[-limit:]}

@app.post("/watch/send")
def send_msg(req: SendReq, authorization: str | None = Header(default=None)):
    check_auth(authorization)
    MESSAGES.setdefault(req.chat_id, []).append(
        {"text": req.text, "out": True, "ts": int(time.time())}
    )
    for c in CHATS:
        if c["id"] == req.chat_id:
            c["preview"] = f"Вы: {req.text}"
    return {"ok": True}
