#!/usr/bin/env python3
"""Local inference test script for Qwen3-ASR-1.7B."""

import argparse
import time
from pathlib import Path

import torch
from qwen_asr import Qwen3ASRModel


def main() -> None:
    parser = argparse.ArgumentParser(description="Test local Qwen3-ASR-1.7B inference")
    parser.add_argument(
        "audio",
        nargs="*",
        help="Path(s) or URL(s) to audio file(s) (.wav, .mp3, .flac, etc.)",
    )
    parser.add_argument(
        "--model",
        default=str(Path(__file__).resolve().parent.parent / "models" / "Qwen3-ASR-1.7B"),
        help="Local model directory (default: ./models/Qwen3-ASR-1.7B)",
    )
    parser.add_argument(
        "--language",
        default=None,
        help="Force language (e.g. Chinese, English). Default: auto-detect",
    )
    parser.add_argument(
        "--device",
        default="cuda:0" if torch.cuda.is_available() else "cpu",
        help="Device map (default: cuda:0 if available else cpu)",
    )
    parser.add_argument(
        "--max-new-tokens",
        type=int,
        default=512,
        help="Max tokens to generate (default: 512)",
    )
    args = parser.parse_args()

    if not args.audio:
        parser.error("请至少提供一个音频文件路径或 URL，例如: .venv/bin/python test_asr.py sample.wav")

    dtype = torch.bfloat16 if "cuda" in args.device else torch.float32
    print(f"Loading model from: {args.model} (device={args.device}, dtype={dtype})")
    t0 = time.perf_counter()
    model = Qwen3ASRModel.from_pretrained(
        args.model,
        dtype=dtype,
        device_map=args.device,
        max_inference_batch_size=32,
        max_new_tokens=args.max_new_tokens,
    )
    load_sec = time.perf_counter() - t0
    print(f"Model loaded in {load_sec:.2f}s")

    t1 = time.perf_counter()
    results = model.transcribe(
        audio=args.audio if len(args.audio) > 1 else args.audio[0],
        language=args.language,
    )
    infer_sec = time.perf_counter() - t1

    for idx, r in enumerate(results):
        print(f"\n--- Audio {idx + 1}: {args.audio[idx]} ---")
        print(f"Language: {r.language}")
        print(f"Text    : {r.text}")

    print(f"\nInference time: {infer_sec:.2f}s")
    if torch.cuda.is_available():
        peak_gb = torch.cuda.max_memory_allocated() / (1024**3)
        print(f"Peak GPU VRAM : {peak_gb:.2f} GB")


if __name__ == "__main__":
    main()
