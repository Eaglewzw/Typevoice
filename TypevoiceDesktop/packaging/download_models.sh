#!/usr/bin/env bash
# Same pinned model revisions and hashes as Typevoice for Windows.
set -euo pipefail
cd "$(dirname "$0")/.."
umask 077
dest="${TYPEVOICE_MODEL_DIR:-$HOME/.local/share/typevoice/models}"
precision=q4_1
asr_only=false
while (($#)); do
    case "$1" in
        --asr) precision="${2:-}"; shift ;;
        --asr-only) asr_only=true ;;
        --help|-h) echo "Usage: bash packaging/download_models.sh [--asr f16|q8_0|q4_1] [--asr-only]"; exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift || exit 2
done
case "$precision" in
    f16) hash=50039a8ef0204ec5a9ab7fad7ecfc88b46da40de4704244d4c111f73c4f2ebad ;;
    q8_0) hash=4c990a317716ca59c316f06f0ba7e8b2ed8d5530318c2264ab152642a0aa6fa6 ;;
    q4_1) hash=0abf26e10bab574b5271abc87c539c995834726413de6bff84cfb79bbc14f34f ;;
    *) echo "Expected --asr f16, q8_0 or q4_1" >&2; exit 2 ;;
esac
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
download_model "qwen3-asr-1.7b-$precision.gguf" Jaffe2718/Qwen3-ASR-GGUF 96fa8ec808ce00bca68fa835209fc8c74424ccb9 "$hash"
if "$asr_only"; then exit 0; fi
download_model Qwen3-4B-Q8_0.gguf Qwen/Qwen3-4B-GGUF bc640142c66e1fdd12af0bd68f40445458f3869b 8c2f07f26af9747e41988551106f149b03eb9b5cb6df636027b6bf6278473300
