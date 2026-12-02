"""SKALA Watch Bridge — HTTPS/JSON + Russian Whisper Voice-to-Text Bridge for SKALA Watch Ultra.

Run on claude-code-server (127.0.0.1:8780 behind https://ai.skala.chat/watch/):
    uvicorn server:app --host 127.0.0.1 --port 8780
"""
import os
import tempfile
import time
from typing import Dict, List
from fastapi import FastAPI, Header, HTTPException, Request
from pydantic import BaseModel

TOKEN = os.environ.get("SKALA_WATCH_TOKEN", "")
app = FastAPI(title="SKALA Watch Bridge")

_whisper_model = None


def get_whisper():
    global _whisper_model
    if _whisper_model is None:
        from faster_whisper import WhisperModel
        device = os.environ.get("WHISPER_DEVICE", "cpu")
        compute = "float16" if device == "cuda" else "int8"
        model_name = os.environ.get("WHISPER_MODEL", "small")
        _whisper_model = WhisperModel(model_name, device=device, compute_type=compute)
    return _whisper_model


CHATS: List[Dict] = [
    {"id": "office", "name": "Офис SKALA",     "preview": "Часы SKALA Ultra v1.0 на связи!"},
    {"id": "dev",    "name": "Команда Dev",    "preview": "Голосовой ответ SKALA подключён"},
    {"id": "fleet",  "name": "Серверная 23/23","preview": "23/23 станций SKALA OS онлайн"},
]
MESSAGES: Dict[str, List[Dict]] = {
    "office": [{"text": "Часы SKALA Ultra v1.0 на связи!", "out": False, "ts": int(time.time())}],
    "dev":    [{"text": "Голосовой ответ SKALA подключён", "out": False, "ts": int(time.time())}],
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


@app.post("/watch/voice")
async def send_voice(
    request: Request,
    chat_id: str = "office",
    sr: int = 8000,
    authorization: str | None = Header(default=None),
):
    check_auth(authorization)
    raw = await request.body()
    if len(raw) < 100:
        raise HTTPException(status_code=400, detail="Empty audio")

    tmp_path = None
    try:
        with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tf:
            tf.write(raw)
            tmp_path = tf.name

        model = get_whisper()
        segments, _ = model.transcribe(tmp_path, language="ru", beam_size=1, vad_filter=True)
        text = " ".join(s.text.strip() for s in segments).strip()
        if not text:
            text = "[Голосовое сообщение]"
    except Exception as e:
        text = f"[Голосовое: {str(e)[:40]}]"
    finally:
        if tmp_path and os.path.exists(tmp_path):
            os.unlink(tmp_path)

    MESSAGES.setdefault(chat_id, []).append(
        {"text": text, "out": True, "ts": int(time.time())}
    )
    for c in CHATS:
        if c["id"] == chat_id:
            c["preview"] = f"Вы: {text}"
    return {"ok": True, "text": text}
