#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="typevoice"
PKG_VER="1.0.0"
ARCH="amd64"
STAGE="${ROOT_DIR}/packaging/deb_stage/${PKG_NAME}_${PKG_VER}_${ARCH}"
OUT_DIR="${ROOT_DIR}/dist"
OUT_DEB="${OUT_DIR}/${PKG_NAME}_${PKG_VER}_${ARCH}.deb"

mkdir -p "${OUT_DIR}"
rm -rf "${STAGE}"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/usr/bin" \
    "${STAGE}/usr/share/${PKG_NAME}" \
    "${STAGE}/usr/share/applications" \
    "${STAGE}/usr/share/icons/hicolor/256x256/apps" \
    "${STAGE}/usr/share/pixmaps" \
    "${STAGE}/usr/lib/systemd/user"

# Install compiled C++ binary + legacy symlink
install -m 0755 "${ROOT_DIR}/app/typevoice" "${STAGE}/usr/bin/typevoice"
ln -sf typevoice "${STAGE}/usr/bin/qwen3-typeless"

# Install app icon
if [[ -f "${ROOT_DIR}/assets/icon.png" ]]; then
    install -m 0644 "${ROOT_DIR}/assets/icon.png" "${STAGE}/usr/share/icons/hicolor/256x256/apps/typevoice.png"
    install -m 0644 "${ROOT_DIR}/assets/icon.png" "${STAGE}/usr/share/pixmaps/typevoice.png"
fi

# Install Python inference server
install -m 0644 "${ROOT_DIR}/server/asr_server.py" "${STAGE}/usr/share/${PKG_NAME}/asr_server.py"

# Install smart server launcher wrapper (auto-discovers venv & model, CUDA/CPU auto fallback)
cat > "${STAGE}/usr/bin/qwen3-asr-server" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

find_venv_py() {
    local candidates=(
        "${QWEN3_ASR_VENV:-}"
        "${HOME}/.local/share/typevoice/.venv/bin/python"
        "/opt/typevoice/.venv/bin/python"
        "/home/verser/Python/Qwen3-ASR/.venv/bin/python"
    )
    for c in "${candidates[@]}"; do
        if [[ -n "${c}" && -x "${c}" ]]; then
            echo "${c}"
            return 0
        fi
    done
    return 1
}

find_model_dir() {
    local candidates=(
        "${QWEN3_ASR_MODEL:-}"
        "${HOME}/.local/share/typevoice/models/Qwen3-ASR-1.7B"
        "${HOME}/.local/share/typevoice/Qwen3-ASR-1.7B"
        "/opt/typevoice/models/Qwen3-ASR-1.7B"
        "/home/verser/Python/Qwen3-ASR/models/Qwen3-ASR-1.7B"
        "/home/verser/Python/Qwen3-ASR/Qwen3-ASR-1.7B"
    )
    for c in "${candidates[@]}"; do
        if [[ -n "${c}" && -d "${c}" ]]; then
            echo "${c}"
            return 0
        fi
    done
    return 1
}

VENV_PY="$(find_venv_py || true)"
MODEL_DIR="$(find_model_dir || true)"

if [[ -z "${VENV_PY}" || -z "${MODEL_DIR}" ]]; then
    echo "[Typevoice] 未找到本地 Python 环境或 Qwen3-ASR-1.7B 权重，请先运行: typevoice-setup" >&2
    exit 1
fi

exec "${VENV_PY}" /usr/share/typevoice/asr_server.py --model "${MODEL_DIR}" "$@"
EOF
chmod 0755 "${STAGE}/usr/bin/qwen3-asr-server"

# Install zero-friction one-step setup helper
cat > "${STAGE}/usr/bin/typevoice-setup" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

DATA_DIR="${HOME}/.local/share/typevoice"
mkdir -p "${DATA_DIR}/models"

find_existing_venv() {
    for p in "${QWEN3_ASR_VENV:-}" "${DATA_DIR}/.venv/bin/python" "/opt/typevoice/.venv/bin/python" "/home/verser/Python/Qwen3-ASR/.venv/bin/python"; do
        [[ -n "${p}" && -x "${p}" ]] && echo "${p}" && return 0
    done
    return 1
}

find_existing_model() {
    for p in "${QWEN3_ASR_MODEL:-}" "${DATA_DIR}/models/Qwen3-ASR-1.7B" "${DATA_DIR}/Qwen3-ASR-1.7B" "/opt/typevoice/models/Qwen3-ASR-1.7B" "/home/verser/Python/Qwen3-ASR/models/Qwen3-ASR-1.7B"; do
        [[ -n "${p}" && -f "${p}/config.json" ]] && echo "${p}" && return 0
    done
    return 1
}

if ! find_existing_venv >/dev/null; then
    echo "[Typevoice] 正在准备独立 Python 环境..."
    if ! command -v uv >/dev/null 2>&1; then
        curl -LsSf https://astral.sh/uv/install.sh | sh
        export PATH="${HOME}/.local/bin:${PATH}"
    fi
    uv venv --python 3.12 "${DATA_DIR}/.venv"
    uv pip install --python "${DATA_DIR}/.venv/bin/python" -U qwen-asr fastapi uvicorn requests numpy
fi

if ! find_existing_model >/dev/null; then
    echo "[Typevoice] 正在下载 Qwen3-ASR-1.7B 权重 (~4.4GB)..."
    TARGET="${DATA_DIR}/models/Qwen3-ASR-1.7B"
    if command -v hf >/dev/null 2>&1; then
        ALL_PROXY= all_proxy= HF_HUB_DISABLE_XET=1 hf download Qwen/Qwen3-ASR-1.7B --local-dir "${TARGET}"
    else
        "${DATA_DIR}/.venv/bin/python" -c "from huggingface_hub import snapshot_download; snapshot_download('Qwen/Qwen3-ASR-1.7B', local_dir='${TARGET}')"
    fi
fi

echo "[Typevoice] 启动用户级后台服务..."
systemctl --user daemon-reload
systemctl --user enable --now qwen3-asr-server qwen3-typeless
echo "[Typevoice] 初始化完成！点击右上角托盘图标或按 Right Alt 即可使用。"
EOF
chmod 0755 "${STAGE}/usr/bin/typevoice-setup"

# Example user config
cat > "${STAGE}/usr/share/${PKG_NAME}/config.example" <<'EOF'
# Save to ~/.config/qwen3-typeless/config
hotkey=ralt
mode=toggle
backend=pulse
device=
server_url=http://127.0.0.1:8000/transcribe
language=
polish=true
restore_clipboard=true
EOF

# Desktop entry
cat > "${STAGE}/usr/share/applications/${PKG_NAME}.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Typevoice
Comment=Local Voice Dictation powered by Qwen3-ASR-1.7B
Exec=/usr/bin/typevoice
Icon=typevoice
Terminal=false
Categories=Utility;AudioVideo;
EOF

# Systemd user services
cat > "${STAGE}/usr/lib/systemd/user/qwen3-asr-server.service" <<'EOF'
[Unit]
Description=Typevoice Local Qwen3-ASR-1.7B Inference Server
After=default.target

[Service]
Type=simple
ExecStart=/usr/bin/qwen3-asr-server --host 127.0.0.1 --port 8000
Restart=on-failure
RestartSec=3

[Install]
WantedBy=default.target
EOF

cat > "${STAGE}/usr/lib/systemd/user/qwen3-typeless.service" <<'EOF'
[Unit]
Description=Typevoice Global Voice Dictation (X11)
After=graphical-session.target qwen3-asr-server.service
Wants=qwen3-asr-server.service

[Service]
Type=simple
ExecStart=/usr/bin/typevoice
Restart=on-failure
RestartSec=2

[Install]
WantedBy=graphical-session.target
EOF

# DEBIAN/control
cat > "${STAGE}/DEBIAN/control" <<EOF
Package: ${PKG_NAME}
Version: ${PKG_VER}
Section: sound
Priority: optional
Architecture: ${ARCH}
Depends: libgtk-3-0, libx11-6, libxi6, libxtst6, libpulse0, libasound2, libcurl4
Replaces: qwen3-typeless
Conflicts: qwen3-typeless
Maintainer: Eaglewzw <1460853569@qq.com>
Description: Local Linux voice dictation powered by Qwen3-ASR-1.7B
 Native C++17 X11 + GTK3 voice dictation app with top-right system tray icon,
 history viewer, audio device selector, and automatic GPU/CPU local inference.
EOF

# DEBIAN/postinst
cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/usr/bin/env bash
set -e
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
echo "Typevoice installed. Run 'typevoice-setup' once to initialize engine & services."
EOF

chmod -R go-w "${STAGE}"
chmod 0755 "${STAGE}/DEBIAN" "${STAGE}/DEBIAN/postinst"
dpkg-deb --build --root-owner-group "${STAGE}" "${OUT_DEB}"
rm -rf "${ROOT_DIR}/packaging/deb_stage"
echo "Built: ${OUT_DEB}"
