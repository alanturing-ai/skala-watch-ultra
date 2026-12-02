"""SKALA Watch Bridge — HTTPS/JSON + Russian Whisper Voice-to-Text Bridge for SKALA Watch Ultra.

Run on claude-code-server (127.0.0.1:8780 behind https://ai.skala.chat/watch/):
    uvicorn server:app --host 127.0.0.1 --port 8780
"""
import array
import math
import os
import struct
import tempfile
import time
from typing import Any, Dict, List
from fastapi import FastAPI, Header, HTTPException, Request
from pydantic import BaseModel

TOKEN = os.environ.get("SKALA_WATCH_TOKEN", "")
SYNC_TOKEN = os.environ.get("SKALA_WATCH_SYNC_TOKEN", "skala-watch-sync-20261202")
app = FastAPI(title="SKALA Watch Bridge")

_whisper_model = None


import threading

def get_whisper():
    global _whisper_model
    if _whisper_model is None:
        from faster_whisper import WhisperModel
        device = os.environ.get("WHISPER_DEVICE", "cpu")
        compute = "float16" if device == "cuda" else "int8"
        model_name = os.environ.get("WHISPER_MODEL", "small")
        t0 = time.time()
        try:
            _whisper_model = WhisperModel(model_name, device=device, compute_type=compute, cpu_threads=8, local_files_only=True)
        except Exception:
            _whisper_model = WhisperModel(model_name, device=device, compute_type=compute, cpu_threads=8)
        print(f"[whisper] loaded {model_name} on {device} in {time.time()-t0:.2f}s", flush=True)
    return _whisper_model


@app.on_event("startup")
def _warmup():
    threading.Thread(target=get_whisper, daemon=True).start()


def normalize_wav(raw: bytes) -> tuple[bytes, int, float]:
    """Peak-normalize 16-bit PCM WAV so quiet watch mic audio is crisp for Whisper."""
    if len(raw) <= 44 or raw[:4] != b"RIFF":
        return raw, 0, 0.0
    hdr = raw[:44]
    pcm_bytes = raw[44:]
    n = len(pcm_bytes) // 2
    samples = array.array("h")
    samples.frombytes(pcm_bytes[: n * 2])
    if not samples:
        return raw, 0, 0.0
    # Remove DC offset
    mean = sum(samples) / len(samples)
    centered = [s - mean for s in samples]
    peak = max(abs(x) for x in centered)
    rms = math.sqrt(sum(x * x for x in centered) / len(centered))
    if peak > 50:
        gain = min(40.0, 26000.0 / peak)
        norm = array.array("h", [max(-32768, min(32767, int(x * gain))) for x in centered])
        return hdr + norm.tobytes(), int(peak), round(rms, 1)
    return raw, int(peak), round(rms, 1)


CHATS: List[Dict[str, Any]] = [
    {"id": "office", "name": "Офис SKALA", "preview": "Ожидание синхронизации с Mac..."},
]
MESSAGES: Dict[str, List[Dict[str, Any]]] = {}
OUTBOX: List[Dict[str, Any]] = []


class SendReq(BaseModel):
    chat_id: str
    text: str


class SyncReq(BaseModel):
    chats: List[Dict[str, Any]]
    messages: Dict[str, List[Dict[str, Any]]]


def check_auth(authorization: str | None):
    if TOKEN and authorization != f"Bearer {TOKEN}":
        raise HTTPException(status_code=401, detail="Unauthorized")


def check_sync_auth(authorization: str | None):
    if authorization != f"Bearer {SYNC_TOKEN}":
        raise HTTPException(status_code=401, detail="Unauthorized")


@app.get("/health")
def health():
    return {"ok": True, "service": "skala-watch-bridge", "chats": len(CHATS), "outbox": len(OUTBOX), "whisper_ready": _whisper_model is not None}


@app.post("/watch/sync")
def sync_from_mac(req: SyncReq, authorization: str | None = Header(default=None)):
    check_sync_auth(authorization)
    global CHATS, MESSAGES
    if req.chats:
        CHATS = req.chats[:8]
    if req.messages:
        for cid, msgs in req.messages.items():
            pending = [m for m in MESSAGES.get(cid, []) if m.get("pending")]
            MESSAGES[cid] = msgs[-10:] + pending
    return {"ok": True, "chats": len(CHATS)}


@app.get("/watch/outbox")
def pop_outbox(authorization: str | None = Header(default=None)):
    check_sync_auth(authorization)
    items = list(OUTBOX)
    OUTBOX.clear()
    return {"items": items}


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
    ts = int(time.time())
    MESSAGES.setdefault(req.chat_id, []).append(
        {"text": req.text, "out": True, "ts": ts, "pending": True}
    )
    OUTBOX.append({"chat_id": req.chat_id, "text": req.text, "ts": ts})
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

    norm_wav, peak, rms = normalize_wav(raw)
    try:
        with open("/tmp/last_watch_voice.wav", "wb") as lf:
            lf.write(norm_wav)
    except Exception:
        pass

    tmp_path = None
    t0 = time.time()
    try:
        with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tf:
            tf.write(norm_wav)
            tmp_path = tf.name

        model = get_whisper()
        segments, _ = model.transcribe(tmp_path, language="ru", beam_size=1, vad_filter=False)
        text = " ".join(s.text.strip() for s in segments).strip()
        print(f"[voice] bytes={len(raw)} peak={peak} rms={rms} elapsed={time.time()-t0:.2f}s text={text!r}", flush=True)
        if not text:
            text = "[Тишина — говори ближе к часам]" if peak < 200 else "[Не распознано]"
    except Exception as e:
        print(f"[voice] err: {e}", flush=True)
        text = f"[Ошибка: {str(e)[:36]}]"
    finally:
        if tmp_path and os.path.exists(tmp_path):
            os.unlink(tmp_path)

    ts = int(time.time())
    MESSAGES.setdefault(chat_id, []).append(
        {"text": text, "out": True, "ts": ts, "pending": True}
    )
    OUTBOX.append({"chat_id": chat_id, "text": text, "ts": ts, "voice": True})
    for c in CHATS:
        if c["id"] == chat_id:
            c["preview"] = f"Вы: {text}"
    return {"ok": True, "text": text}
