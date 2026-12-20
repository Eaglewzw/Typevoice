#pragma once

#include <cuda_bf16.h>
#include <cuda_runtime.h>
#include <cstdint>

namespace qwen_asr {

void launchFloatToBf16(const float* in, __nv_bfloat16* out, int n, cudaStream_t stream);

void launchIm2Col3x3S2P1(const __nv_bfloat16* x, __nv_bfloat16* col,
                         int B, int C_in, int H_in, int W_in,
                         cudaStream_t stream);

// Y_nhwc [B, H, W, C] -> Y_nchw [B, C, H, W] with + bias[C] + exact GELU
void launchNhwcBiasGeluToNchw(const __nv_bfloat16* y_nhwc, const __nv_bfloat16* bias,
                              __nv_bfloat16* y_nchw,
                              int B, int C, int H, int W,
                              cudaStream_t stream);

// Y_nhwc [B, F, T, C] -> Y_btcf [B, T, C * F] with + bias[C] + exact GELU
void launchNhwcBiasGeluToBtcf(const __nv_bfloat16* y_nhwc, const __nv_bfloat16* bias,
                              __nv_bfloat16* y_btcf,
                              int B, int C, int F, int T,
                              cudaStream_t stream);

// Add sinusoidal pos_emb[T_out, D] to conv_out[B, T_out, D] and pack valid tokens into out[total_tokens, D]
void launchAudioPosEmbAndPack(const __nv_bfloat16* conv_out, const float* pos_emb,
                              const int* chunk_valid_lens, const int* chunk_offsets,
                              __nv_bfloat16* out,
                              int B, int T_out, int D,
                              cudaStream_t stream);

void launchLayerNorm(const __nv_bfloat16* x, const __nv_bfloat16* weight, const __nv_bfloat16* bias,
                     __nv_bfloat16* out, int rows, int cols, float eps,
                     cudaStream_t stream);

void launchAddBias(__nv_bfloat16* x, const __nv_bfloat16* bias, int rows, int cols,
                   cudaStream_t stream);

void launchAddBiasGelu(__nv_bfloat16* x, const __nv_bfloat16* bias, int rows, int cols,
                       cudaStream_t stream);

void launchAddResidual(__nv_bfloat16* dst, const __nv_bfloat16* src, int n,
                       cudaStream_t stream);

// Audio encoder bidirectional block-diagonal windowed attention
// Q, K, V, O: [T, n_heads * head_dim] where n_heads=16, head_dim=64
void launchAudioWindowedAttention(const __nv_bfloat16* Q, const __nv_bfloat16* K, const __nv_bfloat16* V,
                                  __nv_bfloat16* O, int T, int n_heads, int head_dim, int window_size,
                                  cudaStream_t stream);

// Text decoder RMSNorm: [rows, cols]
void launchRmsNorm(const __nv_bfloat16* x, const __nv_bfloat16* weight,
                   __nv_bfloat16* out, int rows, int cols, float eps,
                   cudaStream_t stream);

// Fused QK-RMSNorm + RoPE + KV Cache write
// Q: [T, n_q_heads, head_dim] (in-place norm+RoPE)
// K: [T, n_kv_heads, head_dim] (norm+RoPE -> written to k_cache[start_pos..start_pos+T-1])
// V: [T, n_kv_heads, head_dim] (copied -> v_cache[start_pos..start_pos+T-1])
void launchQkNormRopeAndCache(
    __nv_bfloat16* Q, const __nv_bfloat16* K, const __nv_bfloat16* V,
    const __nv_bfloat16* q_norm_w, const __nv_bfloat16* k_norm_w,
    __nv_bfloat16* k_cache, __nv_bfloat16* v_cache,
    int T, int start_pos, int n_q_heads, int n_kv_heads, int head_dim,
    float eps, float rope_theta,
    cudaStream_t stream);

// Causal GQA attention for both prefill (T > 1) and decode (T == 1)
void launchCausalGqaAttention(
    const __nv_bfloat16* Q,
    const __nv_bfloat16* k_cache, const __nv_bfloat16* v_cache,
    __nv_bfloat16* O,
    int T, int start_pos, int n_q_heads, int n_kv_heads, int head_dim,
    cudaStream_t stream);

// SwiGLU: out[i] = silu(gate[i]) * up[i]
void launchSwiGlu(const __nv_bfloat16* gate, const __nv_bfloat16* up,
                  __nv_bfloat16* out, int n, cudaStream_t stream);

// Embedding lookup + scatter audio embeddings for prefill
void launchEmbedAndScatterAudio(
    const int* token_ids, const __nv_bfloat16* embed_table,
    const __nv_bfloat16* audio_embeds, __nv_bfloat16* out,
    int T, int hidden_size, int audio_start_idx, int n_audio,
    cudaStream_t stream);

// Single token embedding lookup for decode
void launchEmbedSingleToken(
    int token_id, const __nv_bfloat16* embed_table,
    __nv_bfloat16* out, int hidden_size, cudaStream_t stream);

// Argmax over vocab_size BF16 logits -> writes single int to d_out_idx
void launchArgmax(const __nv_bfloat16* logits, int vocab_size, int* d_out_idx,
                  cudaStream_t stream);

}  // namespace qwen_asr
