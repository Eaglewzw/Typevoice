#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="qwen3-typeless"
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
    "${STAGE}/usr/lib/systemd/user"

# Install compiled C++ binaries
install -m 0755 "${ROOT_DIR}/cpp_typeless/qwen3-typeless" "${STAGE}/usr/bin/qwen3-typeless"
install -m 0755 "${ROOT_DIR}/cpp_realtime/realtime_asr" "${STAGE}/usr/bin/qwen3-asr-realtime"

# Install Python server script
install -m 0644 "${ROOT_DIR}/asr_server.py" "${STAGE}/usr/share/${PKG_NAME}/asr_server.py"

# Install server launcher wrapper
cat > "${STAGE}/usr/bin/qwen3-asr-server" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
VENV_PY="${QWEN3_ASR_VENV:-/home/verser/Python/Qwen3-ASR/.venv/bin/python}"
MODEL_DIR="${QWEN3_ASR_MODEL:-/home/verser/Python/Qwen3-ASR/Qwen3-ASR-1.7B}"
exec "${VENV_PY}" /usr/share/qwen3-typeless/asr_server.py --model "${MODEL_DIR}" "$@"
EOF
chmod 0755 "${STAGE}/usr/bin/qwen3-asr-server"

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
Name=Qwen3 Typeless
Comment=Local AI Voice Dictation powered by Qwen3-ASR-1.7B
Exec=/usr/bin/qwen3-typeless
Icon=audio-input-microphone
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
Description=Qwen3 Typeless Global Voice Dictation (X11)
After=graphical-session.target qwen3-asr-server.service
Wants=qwen3-asr-server.service

[Service]
Type=simple
ExecStart=/usr/bin/qwen3-typeless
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
Maintainer: Local Build <verser@localhost>
Description: Local Typeless-style voice dictation powered by Qwen3-ASR-1.7B
 Native C++17 X11 + GTK3 global push-to-talk and hands-free voice dictation
 client with floating HUD overlay, automatic cursor injection (Ctrl+V /
 Ctrl+Shift+V), PulseAudio/ALSA capture, and local Qwen3-ASR-1.7B backend.
EOF

chmod -R go-w "${STAGE}"
chmod 0755 "${STAGE}/DEBIAN"
dpkg-deb --build --root-owner-group "${STAGE}" "${OUT_DEB}"
echo "Built: ${OUT_DEB}"
