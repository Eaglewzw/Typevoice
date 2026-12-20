#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="typevoice"
PKG_VER="1.0.0"
ARCH="amd64"
STAGE="${ROOT_DIR}/packaging/deb_stage/${PKG_NAME}_${PKG_VER}_${ARCH}"
OUT_DIR="${ROOT_DIR}/dist"
OUT_DEB="${OUT_DIR}/${PKG_NAME}_${PKG_VER}_${ARCH}.deb"
ENGINE_BUILD="${ROOT_DIR}/engine/qwen3-asr.cpp/build"
LLAMA_SERVER="${ROOT_DIR}/engine/llama.cpp/build/bin/llama-server"

mkdir -p "${OUT_DIR}"
rm -rf "${STAGE}"
mkdir -p \
    "${STAGE}/DEBIAN" \
    "${STAGE}/usr/bin" \
    "${STAGE}/usr/lib/${PKG_NAME}" \
    "${STAGE}/usr/share/${PKG_NAME}" \
    "${STAGE}/usr/share/applications" \
    "${STAGE}/usr/share/icons/hicolor/256x256/apps" \
    "${STAGE}/usr/share/pixmaps" \
    "${STAGE}/usr/lib/systemd/user"

# 1. Install pure C++ desktop client + legacy symlink
install -m 0755 "${ROOT_DIR}/app/typevoice" "${STAGE}/usr/bin/typevoice"
ln -sf typevoice "${STAGE}/usr/bin/qwen3-typeless"

# 2. Install pure C++ inference server, polisher server & GGML shared libraries
install -m 0755 "${ROOT_DIR}/server_cpp/typevoice-server" "${STAGE}/usr/bin/typevoice-server"
if [[ -f "${LLAMA_SERVER}" ]]; then
    install -m 0755 "${LLAMA_SERVER}" "${STAGE}/usr/bin/typevoice-polisher"
fi
cp -a "${ENGINE_BUILD}"/libqwen3-asr.so* "${STAGE}/usr/lib/${PKG_NAME}/"
cp -a "${ENGINE_BUILD}"/libggml*.so* "${STAGE}/usr/lib/${PKG_NAME}/"

# 3. Install app icon
if [[ -f "${ROOT_DIR}/assets/icon.png" ]]; then
    install -m 0644 "${ROOT_DIR}/assets/icon.png" "${STAGE}/usr/share/icons/hicolor/256x256/apps/typevoice.png"
    install -m 0644 "${ROOT_DIR}/assets/icon.png" "${STAGE}/usr/share/pixmaps/typevoice.png"
fi

# 4. Install zero-Python server launcher wrapper
cat > "${STAGE}/usr/bin/qwen3-asr-server" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

# Single-instance lock: prevent duplicate 7GB VRAM allocations
LOCK_FILE="${XDG_RUNTIME_DIR:-/tmp}/typevoice-asr-server-${UID}.lock"
exec 9>"${LOCK_FILE}"
if ! flock -n 9; then
    echo "[Typevoice] qwen3-asr-server 已在运行，跳过重复启动。" >&2
    exit 0
fi

find_gguf_model() {
    local candidates=(
        "${QWEN3_ASR_MODEL:-}"
        "${HOME}/.local/share/typevoice/models/qwen3-asr-1.7b-f16.gguf"
        "/opt/typevoice/models/qwen3-asr-1.7b-f16.gguf"
        "/home/verser/Python/Qwen3-ASR/models/qwen3-asr-1.7b-f16.gguf"
    )
    for c in "${candidates[@]}"; do
        if [[ -n "${c}" && -f "${c}" ]]; then
            echo "${c}"
            return 0
        fi
    done
    return 1
}

MODEL_FILE="$(find_gguf_model || true)"
if [[ -z "${MODEL_FILE}" ]]; then
    echo "[Typevoice] 未找到 GGUF 模型权重 (qwen3-asr-1.7b-f16.gguf)，请将模型放入 ~/.local/share/typevoice/models/ 或设置 QWEN3_ASR_MODEL" >&2
    exit 1
fi

export LD_LIBRARY_PATH="/usr/lib/typevoice${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
export QWEN_USE_VRAM="${QWEN_USE_VRAM:-1}"
exec /usr/bin/typevoice-server -m "${MODEL_FILE}" "$@"
EOF
chmod 0755 "${STAGE}/usr/bin/qwen3-asr-server"

# 4b. Install pure C++ Qwen3-1.7B polisher launcher wrapper
cat > "${STAGE}/usr/bin/qwen3-polisher-server" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

# Single-instance lock: prevent duplicate polisher instances
LOCK_FILE="${XDG_RUNTIME_DIR:-/tmp}/typevoice-polisher-${UID}.lock"
exec 9>"${LOCK_FILE}"
if ! flock -n 9; then
    echo "[Typevoice Polisher] typevoice-polisher 已在运行，跳过重复启动。" >&2
    exit 0
fi

find_polish_model() {
    local candidates=(
        "${TYPEVOICE_POLISH_MODEL:-}"
        "${HOME}/.local/share/typevoice/models/Qwen3-1.7B-Q8_0.gguf"
        "/opt/typevoice/models/Qwen3-1.7B-Q8_0.gguf"
        "/home/verser/Python/Qwen3-ASR/models/Qwen3-1.7B-Q8_0.gguf"
    )
    for c in "${candidates[@]}"; do
        if [[ -n "${c}" && -f "${c}" ]]; then
            echo "${c}"
            return 0
        fi
    done
    return 1
}

MODEL_FILE="$(find_polish_model || true)"
if [[ -z "${MODEL_FILE}" ]]; then
    echo "[Typevoice Polisher] 未找到 Qwen3-1.7B-Q8_0.gguf，口语整理服务暂不启动。" >&2
    exit 0
fi

exec /usr/bin/typevoice-polisher \
    -m "${MODEL_FILE}" \
    --host 127.0.0.1 \
    --port 8001 \
    -c 2048 \
    --reasoning-budget 0 \
    "$@"
EOF
chmod 0755 "${STAGE}/usr/bin/qwen3-polisher-server"

# 5. Install one-step setup helper (pure C++, zero Python runtime!)
cat > "${STAGE}/usr/bin/typevoice-setup" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

mkdir -p "${HOME}/.local/share/typevoice/models"
echo "[Typevoice] 启用纯 C++ 语音识别、Qwen3-1.7B 口语整理与桌面听写服务..."
systemctl --user daemon-reload
systemctl --user disable qwen3-asr-server typevoice-polisher >/dev/null 2>&1 || true
systemctl --user enable --now qwen3-typeless
echo "[Typevoice] 已就绪！点击右上角托盘图标或轻按 Right Alt 即可开始语音输入。"
EOF
chmod 0755 "${STAGE}/usr/bin/typevoice-setup"

# 6. Example user config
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
sound_cue=true
EOF

# 7. Desktop entry
cat > "${STAGE}/usr/share/applications/${PKG_NAME}.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Typevoice
Comment=Local Pure C++ Voice Dictation powered by Qwen3-ASR-1.7B
Exec=/usr/bin/typevoice
Icon=typevoice
Terminal=false
Categories=Utility;AudioVideo;
EOF

# 8. Systemd user services (bound to Typevoice lifecycle: start & stop together)
cat > "${STAGE}/usr/lib/systemd/user/qwen3-asr-server.service" <<'EOF'
[Unit]
Description=Typevoice Local Pure C++ Qwen3-ASR-1.7B Server (GGML CUDA/CPU)
PartOf=qwen3-typeless.service
After=default.target

[Service]
Type=simple
ExecStart=/usr/bin/qwen3-asr-server --host 127.0.0.1 --port 8000
Restart=on-failure
RestartSec=3
EOF

cat > "${STAGE}/usr/lib/systemd/user/typevoice-polisher.service" <<'EOF'
[Unit]
Description=Typevoice Local Pure C++ Qwen3-1.7B Text Polisher (llama.cpp)
PartOf=qwen3-typeless.service
After=default.target

[Service]
Type=simple
ExecStart=/usr/bin/qwen3-polisher-server
Restart=on-failure
RestartSec=3
EOF

cat > "${STAGE}/usr/lib/systemd/user/qwen3-typeless.service" <<'EOF'
[Unit]
Description=Typevoice Global Voice Dictation (X11)
After=graphical-session.target
Wants=qwen3-asr-server.service typevoice-polisher.service

[Service]
Type=simple
ExecStart=/usr/bin/typevoice
Restart=on-failure
RestartSec=2

[Install]
WantedBy=graphical-session.target
EOF

# 9. DEBIAN/control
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
Description: Pure C++ local Linux voice dictation powered by Qwen3-ASR-1.7B
 100% pure C++ X11 + GTK3 voice dictation app with GGML CUDA/CPU local
 inference server (zero Python runtime), top-right system tray menu,
 searchable history, microphone switcher, and tactile audio cues.
EOF

# 10. DEBIAN/postinst
cat > "${STAGE}/DEBIAN/postinst" <<'EOF'
#!/usr/bin/env bash
set -e
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi

# Automatically enable & restart user services for the installing desktop user
if [[ -n "${SUDO_USER:-}" && "${SUDO_USER}" != "root" ]]; then
    # Stop any desktop-launched old typevoice instance so the newly installed binary takes over cleanly
    pkill -x -u "${SUDO_USER}" typevoice >/dev/null 2>&1 || true
    sleep 0.3
    USER_UID="$(id -u "${SUDO_USER}" 2>/dev/null || true)"
    if [[ -n "${USER_UID}" && -S "/run/user/${USER_UID}/bus" ]]; then
        su - "${SUDO_USER}" -c "XDG_RUNTIME_DIR=/run/user/${USER_UID} DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/${USER_UID}/bus systemctl --user daemon-reload && XDG_RUNTIME_DIR=/run/user/${USER_UID} DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/${USER_UID}/bus systemctl --user disable qwen3-asr-server typevoice-polisher >/dev/null 2>&1 || true; XDG_RUNTIME_DIR=/run/user/${USER_UID} DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/${USER_UID}/bus systemctl --user enable --now qwen3-typeless && XDG_RUNTIME_DIR=/run/user/${USER_UID} DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/${USER_UID}/bus systemctl --user restart qwen3-typeless qwen3-asr-server typevoice-polisher" >/dev/null 2>&1 || true
    fi
fi

echo "Typevoice installed and services started automatically!"
EOF

chmod -R go-w "${STAGE}"
chmod 0755 "${STAGE}/DEBIAN" "${STAGE}/DEBIAN/postinst"
dpkg-deb --build --root-owner-group "${STAGE}" "${OUT_DEB}"
rm -rf "${ROOT_DIR}/packaging/deb_stage"
echo "Built: ${OUT_DEB}"
