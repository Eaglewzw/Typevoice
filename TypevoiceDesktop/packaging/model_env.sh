# Shared by the two local service launchers. Never source user-editable settings.
bindir="$(dirname "$(readlink -f "$0")")"
config="$HOME/.config/qwen3-typeless/config"
runtime="${XDG_RUNTIME_DIR:-/tmp}"
umask 077
use_gpu=true
if grep -qx 'gpu=false' "$config" 2>/dev/null || [[ "${CUDA_VISIBLE_DEVICES-}" == "-1" ]]; then
    use_gpu=false
    export CUDA_VISIBLE_DEVICES=-1
fi

find_model() {
    local override="$1" dir name
    shift
    if [[ -n "$override" ]]; then
        [[ -f "$override" ]] || { echo "未找到指定模型 $override" >&2; return 1; }
        printf '%s\n' "$override"
        return
    fi
    for name in "$@"; do
        for dir in "${TYPEVOICE_MODEL_DIR:-$HOME/.local/share/typevoice/models}" \
                   "$bindir/../models" "/opt/typevoice/models" \
                   "$HOME/Python/Qwen3-ASR/TypevoiceDesktop/models"; do
            if [[ -f "$dir/$name" ]]; then
                printf '%s\n' "$dir/$name"
                return
            fi
        done
    done
    echo "未找到模型 $*，请检查 ~/.local/share/typevoice/models" >&2
    return 1
}
