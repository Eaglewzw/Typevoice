#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="typevoice"
PKG_VER="1.0.0"
ARCH="amd64"
STAGE="${ROOT_DIR}/packaging/deb_stage/${PKG_NAME}_${PKG_VER}_${ARCH}"
OUT_DEB="${ROOT_DIR}/${PKG_NAME}_${PKG_VER}_${ARCH}.deb"

rm -rf "${STAGE}"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/usr/bin" \
    "${STAGE}/usr/share/${PKG_NAME}" \
    "${STAGE}/usr/share/applications" \
    "${STAGE}/usr/share/icons/hicolor/256x256/apps" \
    "${STAGE}/usr/share/pixmaps" \
    "${STAGE}/usr/lib/systemd/user"

# Install app icon if present
if [[ -f "${ROOT_DIR}/assets/typevoice-icon.png" ]]; then
    install -m 0644 "${ROOT_DIR}/assets/typevoice-icon.png" "${STAGE}/usr/share/icons/hicolor/256x256/apps/typevoice.png"
    install -m 0644 "${ROOT_DIR}/assets/typevoice-icon.png" "${STAGE}/usr/share/pixmaps/typevoice.png"
fi

# Install compiled C++ binaries + backward-compatible symlink
install -m 0755 "${ROOT_DIR}/cpp_typeless/qwen3-typeless" "${STAGE}/usr/bin/typevoice"
ln -sf typevoice "${STAGE}/usr/bin/qwen3-typeless"
install -m 0755 "${ROOT_DIR}/cpp_realtime/realtime_asr" "${STAGE}/usr/bin/qwen3-asr-realtime"

# Install Python server script
install -m 0644 "${ROOT_DIR}/asr_server.py" "${STAGE}/usr/share/${PKG_NAME}/asr_server.py"

# Install server launcher wrapper with auto-discovery
cat > "${STAGE}/usr/bin/qwen3-asr-server" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

SEARCH_DIRS=(
    "${HOME}/.local/share/typevoice"
    "/opt/typevoice"
    "/home/verser/Python/Qwen3-ASR"
)

VENV_PY="${QWEN3_ASR_VENV:-}"
if [[ -z "${VENV_PY}" ]]; then
    for d in "${SEARCH_DIRS[@]}"; do
        if [[ -x "${d}/.venv/bin/python" ]]; then
            VENV_PY="${d}/.venv/bin/python"
            break
        fi
    done
fi

MODEL_DIR="${QWEN3_ASR_MODEL:-}"
if [[ -z "${MODEL_DIR}" ]]; then
    for d in "${SEARCH_DIRS[@]}"; do
        if [[ -d "${d}/Qwen3-ASR-1.7B" ]]; then
            MODEL_DIR="${d}/Qwen3-ASR-1.7B"
            break
        fi
    done
fi

if [[ -z "${VENV_PY}" || ! -x "${VENV_PY}" || -z "${MODEL_DIR}" || ! -d "${MODEL_DIR}" ]]; then
    echo "[Typevoice] Python runtime or Qwen3-ASR-1.7B model not initialized yet." >&2
    echo "[Typevoice] Run 'typevoice-setup' to automatically download and configure them." >&2
    exit 1
fi

exec "${VENV_PY}" /usr/share/typevoice/asr_server.py --model "${MODEL_DIR}" "$@"
EOF
chmod 0755 "${STAGE}/usr/bin/qwen3-asr-server"

# Install zero-friction bootstrap script
cat > "${STAGE}/usr/bin/typevoice-setup" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

DATA_DIR="${HOME}/.local/share/typevoice"
SEARCH_DIRS=(
    "${DATA_DIR}"
    "/opt/typevoice"
    "/home/verser/Python/Qwen3-ASR"
)

mkdir -p "${DATA_DIR}"

# 1. Discover or create Python 3.12 virtualenv
VENV_PY="${QWEN3_ASR_VENV:-}"
if [[ -z "${VENV_PY}" ]]; then
    for d in "${SEARCH_DIRS[@]}"; do
        if [[ -x "${d}/.venv/bin/python" ]]; then
            VENV_PY="${d}/.venv/bin/python"
            break
        fi
    done
fi

if [[ -z "${VENV_PY}" || ! -x "${VENV_PY}" ]]; then
    echo "[Typevoice] Setting up Python 3.12 environment in ${DATA_DIR}/.venv ..."
    export PATH="${HOME}/.local/bin:${HOME}/.cargo/bin:${PATH}"
    if ! command -v uv >/dev/null 2>&1; then
        echo "[Typevoice] Installing uv ..."
        curl -LsSf https://astral.sh/uv/install.sh | sh
        export PATH="${HOME}/.local/bin:${HOME}/.cargo/bin:${PATH}"
    fi
    uv venv --python 3.12 "${DATA_DIR}/.venv"
    VENV_PY="${DATA_DIR}/.venv/bin/python"
    echo "[Typevoice] Installing qwen-asr and server dependencies ..."
    uv pip install --python "${VENV_PY}" qwen-asr fastapi uvicorn requests numpy
else
    echo "[Typevoice] Found existing Python environment: ${VENV_PY}"
fi

# 2. Discover or download Qwen3-ASR-1.7B model
MODEL_DIR="${QWEN3_ASR_MODEL:-}"
if [[ -z "${MODEL_DIR}" ]]; then
    for d in "${SEARCH_DIRS[@]}"; do
        if [[ -d "${d}/Qwen3-ASR-1.7B" ]] && [[ -n "$(ls -A "${d}/Qwen3-ASR-1.7B" 2>/dev/null)" ]]; then
            MODEL_DIR="${d}/Qwen3-ASR-1.7B"
            break
        fi
    done
fi

if [[ -z "${MODEL_DIR}" || ! -d "${MODEL_DIR}" ]]; then
    MODEL_DIR="${DATA_DIR}/Qwen3-ASR-1.7B"
    echo "[Typevoice] Downloading Qwen/Qwen3-ASR-1.7B to ${MODEL_DIR} ..."
    if ! HF_HUB_DISABLE_XET=1 "${VENV_PY}" -c "
from huggingface_hub import snapshot_download
snapshot_download(repo_id='Qwen/Qwen3-ASR-1.7B', local_dir='${MODEL_DIR}')
"; then
        echo "[Typevoice] Hugging Face download failed; trying ModelScope ..."
        export PATH="${HOME}/.local/bin:${HOME}/.cargo/bin:${PATH}"
        if command -v uv >/dev/null 2>&1; then
            uv pip install --python "${VENV_PY}" modelscope
        else
            "${VENV_PY}" -m pip install modelscope
        fi
        "${VENV_PY}" -c "
from modelscope.hub.snapshot_download import snapshot_download
snapshot_download('Qwen/Qwen3-ASR-1.7B', local_dir='${MODEL_DIR}')
"
    fi
else
    echo "[Typevoice] Found existing model: ${MODEL_DIR}"
fi

# 3. Enable and start user systemd services
if command -v systemctl >/dev/null 2>&1; then
    echo "[Typevoice] Enabling and starting user services ..."
    systemctl --user daemon-reload || true
    systemctl --user enable --now qwen3-asr-server qwen3-typeless
fi

echo "[Typevoice] Setup complete! Launch 'typevoice' or press Right Alt to dictate."
EOF
chmod 0755 "${STAGE}/usr/bin/typevoice-setup"

# Example user config
cat > "${STAGE}/usr/share/${PKG_NAME}/config.example" <<'EOF'
# Save to ~/.config/qwen3-typeless/config
# Global hotkey: ralt (Right Alt), rctrl, f9, f8, super_r, caps
hotkey=ralt
# Mode: toggle (tap to start, tap again to stop & paste) or ptt (hold to speak)
mode=toggle
# Audio backend: pulse (recommended for desktop) or alsa
backend=pulse
# Optional device name (for ALSA UGREEN USB mic use: backend=alsa + device=plughw:2,0)
device=
# Local Qwen3-ASR server URL
server_url=http://127.0.0.1:8000/transcribe
# Force language (leave empty for auto-detect)
language=
# AI text polishing (if server started with --llm-url & --llm-model)
polish=true
# Restore previous clipboard content after pasting
restore_clipboard=true
EOF

# Desktop entry
cat > "${STAGE}/usr/share/applications/${PKG_NAME}.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Typevoice
Comment=Local AI Voice Dictation powered by Qwen3-ASR-1.7B
Exec=/usr/bin/typevoice
Icon=typevoice
Terminal=false
Categories=Utility;AudioVideo;
EOF

# Systemd user service for local GPU ASR server
cat > "${STAGE}/usr/lib/systemd/user/qwen3-asr-server.service" <<'EOF'
[Unit]
Description=Qwen3-ASR-1.7B Local GPU Inference Server
After=default.target

[Service]
Type=simple
ExecStart=/usr/bin/qwen3-asr-server --host 127.0.0.1 --port 8000
Restart=on-failure
RestartSec=3

[Install]
WantedBy=default.target
EOF

# Systemd user service for Typeless global dictation daemon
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
Maintainer: Local Build <verser@localhost>
Description: Typevoice local voice dictation powered by Qwen3-ASR-1.7B
 Native C++17 X11 + GTK3 global push-to-talk and hands-free voice dictation
 client with floating HUD overlay, automatic cursor injection (Ctrl+V /
 Ctrl+Shift+V), PulseAudio/ALSA capture, and local Qwen3-ASR-1.7B backend.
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
echo "Typevoice installed! Run 'typevoice-setup' once to initialize the ASR model & services."
echo "Then launch 'typevoice' from your app menu (or press Right Alt to dictate)."
EOF

chmod -R go-w "${STAGE}"
chmod 0755 "${STAGE}/DEBIAN"
chmod 0755 "${STAGE}/DEBIAN/postinst"
dpkg-deb --build --root-owner-group "${STAGE}" "${OUT_DEB}"
echo "Built: ${OUT_DEB}"
