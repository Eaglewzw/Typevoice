#!/usr/bin/env bash
# Same pinned model revisions and hashes as Typevoice for Windows.
set -euo pipefail
cd "$(dirname "$0")/.."
dest="${TYPEVOICE_MODEL_DIR:-models}"
mkdir -p "$dest"
download_model() {
    local path="$dest/$1" url="https://huggingface.co/$2/resolve/$3/$1?download=true" hash="$4"
    if [[ -f "$path" ]]; then
        printf '%s  %s\n' "$hash" "$path" | sha256sum -c -
        return
    fi
    curl -L --proto '=https' --fail --retry 2 --connect-timeout 20 --speed-limit 1024 --speed-time 60 -C - -o "$path.part" "$url"
    printf '%s  %s\n' "$hash" "$path.part" | sha256sum -c -
    mv -n "$path.part" "$path"
}
download_model qwen3-asr-1.7b-q4_1.gguf Jaffe2718/Qwen3-ASR-GGUF 96fa8ec808ce00bca68fa835209fc8c74424ccb9 0abf26e10bab574b5271abc87c539c995834726413de6bff84cfb79bbc14f34f
download_model Qwen3-4B-Q8_0.gguf Qwen/Qwen3-4B-GGUF bc640142c66e1fdd12af0bd68f40445458f3869b 8c2f07f26af9747e41988551106f149b03eb9b5cb6df636027b6bf6278473300
