import os
import tempfile
import subprocess
import requests
from fastapi import FastAPI, Request, Response
import edge_tts

app = FastAPI()

DEFAULT_GEMINI_KEY = os.getenv("GEMINI_API_KEY", "")
DEFAULT_MODEL = os.getenv("GEMINI_MODEL", "gemini-2.5-flash")
VOICE = os.getenv("TTS_VOICE", "en-IN-PrabhatNeural")


def transcribe_wav(wav_bytes: bytes) -> str:
    try:
        from faster_whisper import WhisperModel
        with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as f:
            f.write(wav_bytes)
            path = f.name
        try:
            model = WhisperModel("base", device="cpu", compute_type="int8")
            segments, _ = model.transcribe(path)
            return " ".join(seg.text.strip() for seg in segments).strip()
        finally:
            if os.path.exists(path):
                os.remove(path)
    except Exception as e:
        print(f"[STT fallback] {e}")
        return ""


def ask_gemini_rest(prompt: str, api_key: str, model: str) -> str:
    key = api_key or DEFAULT_GEMINI_KEY
    mdl = model or DEFAULT_MODEL
    if not key:
        return "Gemini API key is missing."
    url = f"https://generativelanguage.googleapis.com/v1beta/models/{mdl}:generateContent?key={key}"
    payload = {
        "contents": [{
            "parts": [{
                "text": (
                    "You are Jarvis, a concise voice assistant. Reply in 1-2 short sentences. "
                    f"User said: {prompt}"
                )
            }]
        }]
    }
    r = requests.post(url, json=payload, timeout=20)
    if r.status_code != 200:
        print(f"[Gemini ERR] {r.status_code} {r.text[:200]}")
        return "Sorry, Gemini request failed."
    data = r.json()
    try:
        return data["candidates"][0]["content"]["parts"][0]["text"].strip()
    except Exception:
        return "No response generated."


async def tts_to_mp3(text: str) -> bytes:
    communicate = edge_tts.Communicate(text, VOICE)
    buf = bytearray()
    async for chunk in communicate.stream():
        if chunk["type"] == "audio":
            buf.extend(chunk["data"])
    return bytes(buf)


def mp3_to_pcm16_16k_mono(mp3_bytes: bytes) -> bytes:
    with tempfile.NamedTemporaryFile(suffix=".mp3", delete=False) as f:
        f.write(mp3_bytes)
        mp3_path = f.name
    try:
        proc = subprocess.run(
            [
                "ffmpeg", "-y", "-i", mp3_path,
                "-f", "s16le", "-acodec", "pcm_s16le",
                "-ac", "1", "-ar", "16000", "-"
            ],
            capture_output=True,
            check=True,
        )
        return proc.stdout
    finally:
        if os.path.exists(mp3_path):
            os.remove(mp3_path)


@app.post("/voice")
async def voice_endpoint(request: Request):
    wav_bytes = await request.body()
    api_key = request.headers.get("X-Gemini-Key", "")
    model = request.headers.get("X-Gemini-Model", "")

    transcript = transcribe_wav(wav_bytes)
    if not transcript:
        transcript = "Hello Jarvis, give a quick status greeting."

    reply_text = ask_gemini_rest(transcript, api_key, model)
    print(f"[USER] {transcript} -> [JARVIS] {reply_text}")

    mp3_bytes = await tts_to_mp3(reply_text)
    pcm_bytes = mp3_to_pcm16_16k_mono(mp3_bytes)
    return Response(content=pcm_bytes, media_type="application/octet-stream")
