#!/usr/bin/env python3
"""Local HTTP inference server for Qwen3-ASR-1.7B with optional Typeless-style AI polish."""

import argparse
import os
import threading
import time
from pathlib import Path

import numpy as np
import requests
import torch
import uvicorn
from fastapi import FastAPI, Query, Request
from fastapi.responses import JSONResponse
from qwen_asr import Qwen3ASRModel

app = FastAPI(title="Qwen3-ASR Local Server")

_model: Qwen3ASRModel | None = None
_lock = threading.Lock()
_polish_cfg: dict[str, str] = {}

POLISH_SYSTEM_PROMPT = (
    "你是一个语音听写润色助手（类似 Typeless）。"
    "请将用户的口语语音识别文本整理为干净、自然的书面表达：\n"
    "1. 去除口癖、语气词和无意义重复（如“嗯、啊、那个、就是说、然后呢”等）。\n"
    "2. 如果说话人在句中自我纠正（如“发给张三——不对，发给李四”），只保留最终意图。\n"
    "3. 补全合理的标点符号和分段，但不要改变原意、不要扩写、不要添加额外解释。\n"
    "4. 仅输出整理后的最终文本，不要加引号或前缀。"
)


def polish_text(raw_text: str) -> str:
    url = _polish_cfg.get("url", "")
    model = _polish_cfg.get("model", "")
    if not url or not model or not raw_text.strip():
        return raw_text
    headers = {"Content-Type": "application/json"}
    api_key = _polish_cfg.get("api_key", "")
    if api_key:
        headers["Authorization"] = f"Bearer {api_key}"
    payload = {
        "model": model,
        "temperature": 0.1,
        "messages": [
            {"role": "system", "content": POLISH_SYSTEM_PROMPT},
            {"role": "user", "content": raw_text},
        ],
    }
    try:
        resp = requests.post(url, json=payload, headers=headers, timeout=15)
        resp.raise_for_status()
        cleaned = resp.json()["choices"][0]["message"]["content"].strip()
        return cleaned if cleaned else raw_text
    except Exception as exc:
        print(f"[Server] AI polish failed, falling back to raw ASR: {exc}")
        return raw_text


@app.get("/health")
def health() -> dict:
    return {
        "status": "ok",
        "model_loaded": _model is not None,
        "polish_enabled": bool(_polish_cfg.get("url") and _polish_cfg.get("model")),
    }


@app.post("/transcribe")
async def transcribe(
    request: Request,
    sample_rate: int = Query(16000, ge=8000, le=48000),
    language: str | None = Query(None),
    polish: bool = Query(True),
) -> JSONResponse:
    """Accept raw int16 little-endian mono PCM bytes and return JSON transcript."""
    if _model is None:
        return JSONResponse({"error": "model not loaded"}, status_code=503)

    pcm_bytes = await request.body()
    if len(pcm_bytes) < 2:
        return JSONResponse({"language": "", "text": "", "raw_text": "", "elapsed_ms": 0.0})

    audio_np = np.frombuffer(pcm_bytes, dtype=np.int16).astype(np.float32) / 32768.0
    duration_s = len(audio_np) / float(sample_rate)

    t0 = time.perf_counter()
    with _lock:
        results = _model.transcribe(
            audio=(audio_np, sample_rate),
            language=language if language else None,
        )
    r = results[0]
    raw_text = (r.text or "").strip()
    final_text = polish_text(raw_text) if polish else raw_text
    elapsed_ms = (time.perf_counter() - t0) * 1000.0

    return JSONResponse(
        {
            "language": r.language or "",
            "text": final_text,
            "raw_text": raw_text,
            "audio_sec": round(duration_s, 2),
            "elapsed_ms": round(elapsed_ms, 1),
        }
    )


def main() -> None:
    global _model
    parser = argparse.ArgumentParser(description="Run local Qwen3-ASR HTTP server")
    parser.add_argument(
        "--model",
        default=os.environ.get(
            "QWEN3_ASR_MODEL",
            str(Path(__file__).resolve().parent.parent / "models" / "Qwen3-ASR-1.7B"),
        ),
        help="Local model directory",
    )
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument(
        "--device",
        default="cuda:0" if torch.cuda.is_available() else "cpu",
    )
    parser.add_argument("--max-new-tokens", type=int, default=512)
    parser.add_argument(
        "--llm-url",
        default=os.environ.get("QWEN3_ASR_LLM_URL", ""),
        help="Optional OpenAI-compatible chat/completions URL for Typeless-style text polishing",
    )
    parser.add_argument(
        "--llm-model",
        default=os.environ.get("QWEN3_ASR_LLM_MODEL", ""),
        help="LLM model name for polishing (e.g. qwen2.5:3b)",
    )
    parser.add_argument(
        "--llm-api-key",
        default=os.environ.get("QWEN3_ASR_LLM_API_KEY", ""),
        help="Optional API key for LLM polishing endpoint",
    )
    args = parser.parse_args()

    if args.llm_url and args.llm_model:
        _polish_cfg["url"] = args.llm_url
        _polish_cfg["model"] = args.llm_model
        _polish_cfg["api_key"] = args.llm_api_key
        print(f"[Server] Typeless AI polish enabled -> {args.llm_model} @ {args.llm_url}")

    dtype = torch.bfloat16 if "cuda" in args.device else torch.float32
    print(f"[Server] Loading {args.model} on {args.device} ({dtype})...")
    t0 = time.perf_counter()
    _model = Qwen3ASRModel.from_pretrained(
        args.model,
        dtype=dtype,
        device_map=args.device,
        max_inference_batch_size=8,
        max_new_tokens=args.max_new_tokens,
    )
    print(f"[Server] Loaded in {time.perf_counter() - t0:.2f}s. Listening on http://{args.host}:{args.port}")
    uvicorn.run(app, host=args.host, port=args.port, log_level="warning")


if __name__ == "__main__":
    main()
