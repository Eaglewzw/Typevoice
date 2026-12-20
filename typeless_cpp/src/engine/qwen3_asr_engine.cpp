#include "qwen3_asr_engine.h"

#include "cuda_kernels.cuh"
#include "safetensors.h"

#include <cublas_v2.h>
#include <cuda_bf16.h>
#include <cuda_runtime.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace qwen_asr {

namespace {

// Fixed Qwen3-ASR-1.7B model dimensions (verified from config.json)
constexpr int kAudioDModel = 1024;
constexpr int kAudioHeads = 16;
constexpr int kAudioHeadDim = 64;
constexpr int kAudioFfnDim = 4096;
constexpr int kAudioLayers = 24;
constexpr int kAudioConvHidden = 480;
constexpr int kAudioOutputDim = 2048;
constexpr int kAudioNWindow = 50;
constexpr int kAudioNWindowInfer = 800;
constexpr int kAudioMaxSourcePos = 1500;
constexpr float kAudioLnEps = 1e-5f;

constexpr int kTextHidden = 2048;
constexpr int kTextIntermediate = 6144;
constexpr int kTextLayers = 28;
constexpr int kTextQHeads = 16;
constexpr int kTextKVHeads = 8;
constexpr int kTextHeadDim = 128;
constexpr int kTextVocabSize = 151936;
constexpr float kTextRmsEps = 1e-6f;
constexpr float kTextRopeTheta = 1000000.0f;

constexpr int kMaxSeqLen = 4096;

inline void cudaCheck(cudaError_t err, const char* what) {
    if (err != cudaSuccess) {
        throw std::runtime_error(std::string(what) + ": " + cudaGetErrorString(err));
    }
}

inline void cublasCheck(cublasStatus_t st, const char* what) {
    if (st != CUBLAS_STATUS_SUCCESS) {
        throw std::runtime_error(std::string(what) + " failed (status=" + std::to_string(st) + ")");
    }
}

int getFeatExtractOutputLen(int input_len) {
    int leave = input_len % 100;
    int feat = (leave - 1) / 2 + 1;
    int out = ((feat - 1) / 2 + 1 - 1) / 2 + 1 + (input_len / 100) * 13;
    return out;
}

struct AudioLayerWeights {
    __nv_bfloat16* ln1_w = nullptr;
    __nv_bfloat16* ln1_b = nullptr;
    __nv_bfloat16* q_w = nullptr;
    __nv_bfloat16* q_b = nullptr;
    __nv_bfloat16* k_w = nullptr;
    __nv_bfloat16* k_b = nullptr;
    __nv_bfloat16* v_w = nullptr;
    __nv_bfloat16* v_b = nullptr;
    __nv_bfloat16* o_w = nullptr;
    __nv_bfloat16* o_b = nullptr;
    __nv_bfloat16* ln2_w = nullptr;
    __nv_bfloat16* ln2_b = nullptr;
    __nv_bfloat16* fc1_w = nullptr;
    __nv_bfloat16* fc1_b = nullptr;
    __nv_bfloat16* fc2_w = nullptr;
    __nv_bfloat16* fc2_b = nullptr;
};

struct TextLayerWeights {
    __nv_bfloat16* ln1_w = nullptr;
    __nv_bfloat16* q_w = nullptr;
    __nv_bfloat16* k_w = nullptr;
    __nv_bfloat16* v_w = nullptr;
    __nv_bfloat16* o_w = nullptr;
    __nv_bfloat16* q_norm_w = nullptr;
    __nv_bfloat16* k_norm_w = nullptr;
    __nv_bfloat16* ln2_w = nullptr;
    __nv_bfloat16* gate_w = nullptr;
    __nv_bfloat16* up_w = nullptr;
    __nv_bfloat16* down_w = nullptr;
};

struct TempBuf {
    void* p = nullptr;
    ~TempBuf() { if (p) cudaFree(p); }
    template <typename T>
    T* alloc(size_t count) {
        if (p) cudaFree(p);
        cudaCheck(cudaMalloc(&p, count * sizeof(T)), "cudaMalloc temp");
        return static_cast<T*>(p);
    }
};

}  // namespace

struct Qwen3AsrEngine::Impl {
    cublasHandle_t cublas = nullptr;
    cudaStream_t stream = nullptr;

    // Track all GPU allocations for clean teardown
    std::vector<void*> weight_allocs;

    // Audio tower weights
    __nv_bfloat16* conv1_w = nullptr;
    __nv_bfloat16* conv1_b = nullptr;
    __nv_bfloat16* conv2_w = nullptr;
    __nv_bfloat16* conv2_b = nullptr;
    __nv_bfloat16* conv3_w = nullptr;
    __nv_bfloat16* conv3_b = nullptr;
    __nv_bfloat16* conv_out_w = nullptr;
    __nv_bfloat16* audio_ln_post_w = nullptr;
    __nv_bfloat16* audio_ln_post_b = nullptr;
    __nv_bfloat16* audio_proj1_w = nullptr;
    __nv_bfloat16* audio_proj1_b = nullptr;
    __nv_bfloat16* audio_proj2_w = nullptr;
    __nv_bfloat16* audio_proj2_b = nullptr;
    float* audio_pos_emb = nullptr;  // [kAudioMaxSourcePos, kAudioDModel]
    std::vector<AudioLayerWeights> audio_layers;

    // Text decoder weights
    __nv_bfloat16* embed_tokens_w = nullptr;
    __nv_bfloat16* lm_head_w = nullptr;
    __nv_bfloat16* text_norm_w = nullptr;
    std::vector<TextLayerWeights> text_layers;

    // KV Cache: [kTextLayers][kMaxSeqLen * kTextKVHeads * kTextHeadDim]
    std::vector<__nv_bfloat16*> k_cache;
    std::vector<__nv_bfloat16*> v_cache;

    // Reusable decode buffers
    __nv_bfloat16* d_logits = nullptr;
    int* d_argmax = nullptr;

    ~Impl() {
        for (void* p : weight_allocs) cudaFree(p);
        for (auto* p : k_cache) cudaFree(p);
        for (auto* p : v_cache) cudaFree(p);
        if (d_logits) cudaFree(d_logits);
        if (d_argmax) cudaFree(d_argmax);
        if (audio_pos_emb) cudaFree(audio_pos_emb);
        if (cublas) cublasDestroy(cublas);
        if (stream) cudaStreamDestroy(stream);
    }

    __nv_bfloat16* uploadBf16(const SafetensorsLoader& loader, const std::string& name) {
        const TensorInfo& t = loader.require(name);
        if (t.dtype != "BF16") {
            throw std::runtime_error("Expected BF16 for " + name + ", got " + t.dtype);
        }
        void* d_ptr = nullptr;
        cudaCheck(cudaMalloc(&d_ptr, t.nbytes), "cudaMalloc weight");
        cudaCheck(cudaMemcpy(d_ptr, t.data, t.nbytes, cudaMemcpyHostToDevice), "cudaMemcpy weight");
        weight_allocs.push_back(d_ptr);
        return static_cast<__nv_bfloat16*>(d_ptr);
    }

    // Row-major Y[M, N] = X[M, K] @ W[N, K]^T
    void gemmBf16(const __nv_bfloat16* X, const __nv_bfloat16* W, __nv_bfloat16* Y,
                  int M, int N, int K) {
        const float alpha = 1.0f;
        const float beta = 0.0f;
        cublasCheck(
            cublasGemmEx(
                cublas,
                CUBLAS_OP_T, CUBLAS_OP_N,
                N, M, K,
                &alpha,
                W, CUDA_R_16BF, K,
                X, CUDA_R_16BF, K,
                &beta,
                Y, CUDA_R_16BF, N,
                CUBLAS_COMPUTE_32F,
                CUBLAS_GEMM_DEFAULT_TENSOR_OP),
            "cublasGemmEx");
    }

    // Encode MelSpectrogram [128, n_frames] -> GPU buffer [n_audio_tokens, 2048]
    void encodeAudio(const MelSpectrogram& mel, __nv_bfloat16*& d_audio_out, int& n_audio_tokens) {
        const int n_frames = mel.n_frames;
        const int chunk_max = kAudioNWindow * 2;  // 100
        const int n_chunks = (n_frames + chunk_max - 1) / chunk_max;

        std::vector<int> chunk_lens(n_chunks, chunk_max);
        int rem = n_frames % chunk_max;
        if (rem != 0) chunk_lens[n_chunks - 1] = rem;

        int max_chunk_len = *std::max_element(chunk_lens.begin(), chunk_lens.end());
        std::vector<int> chunk_valid_after_cnn(n_chunks);
        std::vector<int> chunk_offsets(n_chunks);
        int total_tokens = 0;
        int max_t_out = 0;
        for (int b = 0; b < n_chunks; ++b) {
            chunk_valid_after_cnn[b] = getFeatExtractOutputLen(chunk_lens[b]);
            chunk_offsets[b] = total_tokens;
            total_tokens += chunk_valid_after_cnn[b];
            max_t_out = std::max(max_t_out, chunk_valid_after_cnn[b]);
        }
        n_audio_tokens = total_tokens;

        // Pack mel into padded [B, 1, 128, max_chunk_len] float32 on host
        std::vector<float> h_padded(static_cast<size_t>(n_chunks) * 128 * max_chunk_len, 0.0f);
        int frame_off = 0;
        for (int b = 0; b < n_chunks; ++b) {
            int clen = chunk_lens[b];
            for (int f = 0; f < 128; ++f) {
                const float* src = mel.data.data() + static_cast<size_t>(f) * n_frames + frame_off;
                float* dst = h_padded.data() + (static_cast<size_t>(b) * 128 + f) * max_chunk_len;
                std::memcpy(dst, src, static_cast<size_t>(clen) * sizeof(float));
            }
            frame_off += clen;
        }

        // Dimensions through 3x Conv2d(k=3, s=2, p=1)
        const int H0 = 128, W0 = max_chunk_len;
        const int H1 = (H0 + 1) / 2, W1 = (W0 + 1) / 2;  // 64, 50
        const int H2 = (H1 + 1) / 2, W2 = (W1 + 1) / 2;  // 32, 25
        const int H3 = (H2 + 1) / 2, W3 = (W2 + 1) / 2;  // 16, 13

        // Allocate temporary GPU buffers for conv pipeline
        TempBuf b_f32, b_x0, b_col, b_y_nhwc, b_x1, b_x2, b_btcf, b_conv_out;
        TempBuf b_vlens, b_offs;

        float* d_f32 = b_f32.alloc<float>(h_padded.size());
        __nv_bfloat16* d_x0 = b_x0.alloc<__nv_bfloat16>(h_padded.size());
        cudaCheck(cudaMemcpyAsync(d_f32, h_padded.data(), h_padded.size() * sizeof(float),
                                  cudaMemcpyHostToDevice, stream), "memcpy mel");
        launchFloatToBf16(d_f32, d_x0, static_cast<int>(h_padded.size()), stream);

        // Max im2col size is for conv2d2: B * H2 * W2 * 480 * 9
        size_t max_col = std::max<size_t>(
            static_cast<size_t>(n_chunks) * H1 * W1 * 1 * 9,
            std::max<size_t>(
                static_cast<size_t>(n_chunks) * H2 * W2 * kAudioConvHidden * 9,
                static_cast<size_t>(n_chunks) * H3 * W3 * kAudioConvHidden * 9));
        __nv_bfloat16* d_col = b_col.alloc<__nv_bfloat16>(max_col);

        size_t max_nhwc = static_cast<size_t>(n_chunks) * H1 * W1 * kAudioConvHidden;
        __nv_bfloat16* d_y_nhwc = b_y_nhwc.alloc<__nv_bfloat16>(max_nhwc);

        // Conv2d 1: [B, 1, 128, W0] -> [B, 480, 64, W1]
        __nv_bfloat16* d_x1 = b_x1.alloc<__nv_bfloat16>(static_cast<size_t>(n_chunks) * kAudioConvHidden * H1 * W1);
        launchIm2Col3x3S2P1(d_x0, d_col, n_chunks, 1, H0, W0, stream);
        gemmBf16(d_col, conv1_w, d_y_nhwc, n_chunks * H1 * W1, kAudioConvHidden, 1 * 9);
        launchNhwcBiasGeluToNchw(d_y_nhwc, conv1_b, d_x1, n_chunks, kAudioConvHidden, H1, W1, stream);

        // Conv2d 2: [B, 480, 64, W1] -> [B, 480, 32, W2]
        __nv_bfloat16* d_x2 = b_x2.alloc<__nv_bfloat16>(static_cast<size_t>(n_chunks) * kAudioConvHidden * H2 * W2);
        launchIm2Col3x3S2P1(d_x1, d_col, n_chunks, kAudioConvHidden, H1, W1, stream);
        gemmBf16(d_col, conv2_w, d_y_nhwc, n_chunks * H2 * W2, kAudioConvHidden, kAudioConvHidden * 9);
        launchNhwcBiasGeluToNchw(d_y_nhwc, conv2_b, d_x2, n_chunks, kAudioConvHidden, H2, W2, stream);

        // Conv2d 3: [B, 480, 32, W2] -> [B, W3, 480 * 16]
        __nv_bfloat16* d_btcf = b_btcf.alloc<__nv_bfloat16>(static_cast<size_t>(n_chunks) * W3 * kAudioConvHidden * H3);
        launchIm2Col3x3S2P1(d_x2, d_col, n_chunks, kAudioConvHidden, H2, W2, stream);
        gemmBf16(d_col, conv3_w, d_y_nhwc, n_chunks * H3 * W3, kAudioConvHidden, kAudioConvHidden * 9);
        launchNhwcBiasGeluToBtcf(d_y_nhwc, conv3_b, d_btcf, n_chunks, kAudioConvHidden, H3, W3, stream);

        // conv_out Linear: [B * W3, 7680] -> [B * W3, 1024]
        __nv_bfloat16* d_conv_out = b_conv_out.alloc<__nv_bfloat16>(static_cast<size_t>(n_chunks) * W3 * kAudioDModel);
        gemmBf16(d_btcf, conv_out_w, d_conv_out, n_chunks * W3, kAudioDModel, kAudioConvHidden * H3);

        // Add sinusoidal positional embedding per chunk and pack valid tokens -> [total_tokens, 1024]
        int* d_vlens = b_vlens.alloc<int>(n_chunks);
        int* d_offs = b_offs.alloc<int>(n_chunks);
        cudaCheck(cudaMemcpyAsync(d_vlens, chunk_valid_after_cnn.data(), n_chunks * sizeof(int),
                                  cudaMemcpyHostToDevice, stream), "memcpy vlens");
        cudaCheck(cudaMemcpyAsync(d_offs, chunk_offsets.data(), n_chunks * sizeof(int),
                                  cudaMemcpyHostToDevice, stream), "memcpy offs");

        TempBuf b_hidden, b_norm, b_q, b_k, b_v, b_attn, b_proj, b_ffn;
        __nv_bfloat16* d_hidden = b_hidden.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioDModel);
        __nv_bfloat16* d_norm = b_norm.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioDModel);
        __nv_bfloat16* d_q = b_q.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioDModel);
        __nv_bfloat16* d_k = b_k.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioDModel);
        __nv_bfloat16* d_v = b_v.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioDModel);
        __nv_bfloat16* d_attn = b_attn.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioDModel);
        __nv_bfloat16* d_proj = b_proj.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioDModel);
        __nv_bfloat16* d_ffn = b_ffn.alloc<__nv_bfloat16>(static_cast<size_t>(total_tokens) * kAudioFfnDim);

        launchAudioPosEmbAndPack(d_conv_out, audio_pos_emb, d_vlens, d_offs, d_hidden,
                                 n_chunks, W3, kAudioDModel, stream);

        const int window_size = max_t_out * (kAudioNWindowInfer / (kAudioNWindow * 2));

        // 24 Audio Transformer Encoder Layers
        for (int l = 0; l < kAudioLayers; ++l) {
            const auto& lw = audio_layers[l];

            // Self-Attention
            launchLayerNorm(d_hidden, lw.ln1_w, lw.ln1_b, d_norm, total_tokens, kAudioDModel, kAudioLnEps, stream);
            gemmBf16(d_norm, lw.q_w, d_q, total_tokens, kAudioDModel, kAudioDModel);
            launchAddBias(d_q, lw.q_b, total_tokens, kAudioDModel, stream);
            gemmBf16(d_norm, lw.k_w, d_k, total_tokens, kAudioDModel, kAudioDModel);
            launchAddBias(d_k, lw.k_b, total_tokens, kAudioDModel, stream);
            gemmBf16(d_norm, lw.v_w, d_v, total_tokens, kAudioDModel, kAudioDModel);
            launchAddBias(d_v, lw.v_b, total_tokens, kAudioDModel, stream);

            launchAudioWindowedAttention(d_q, d_k, d_v, d_attn, total_tokens, kAudioHeads, kAudioHeadDim, window_size, stream);

            gemmBf16(d_attn, lw.o_w, d_proj, total_tokens, kAudioDModel, kAudioDModel);
            launchAddBias(d_proj, lw.o_b, total_tokens, kAudioDModel, stream);
            launchAddResidual(d_hidden, d_proj, total_tokens * kAudioDModel, stream);

            // FFN
            launchLayerNorm(d_hidden, lw.ln2_w, lw.ln2_b, d_norm, total_tokens, kAudioDModel, kAudioLnEps, stream);
            gemmBf16(d_norm, lw.fc1_w, d_ffn, total_tokens, kAudioFfnDim, kAudioDModel);
            launchAddBiasGelu(d_ffn, lw.fc1_b, total_tokens, kAudioFfnDim, stream);
            gemmBf16(d_ffn, lw.fc2_w, d_proj, total_tokens, kAudioDModel, kAudioFfnDim);
            launchAddBias(d_proj, lw.fc2_b, total_tokens, kAudioDModel, stream);
            launchAddResidual(d_hidden, d_proj, total_tokens * kAudioDModel, stream);
        }

        // ln_post -> proj1 -> GELU -> proj2 -> [total_tokens, 2048]
        launchLayerNorm(d_hidden, audio_ln_post_w, audio_ln_post_b, d_norm, total_tokens, kAudioDModel, kAudioLnEps, stream);
        gemmBf16(d_norm, audio_proj1_w, d_proj, total_tokens, kAudioDModel, kAudioDModel);
        launchAddBiasGelu(d_proj, audio_proj1_b, total_tokens, kAudioDModel, stream);

        cudaCheck(cudaMalloc(&d_audio_out, static_cast<size_t>(total_tokens) * kAudioOutputDim * sizeof(__nv_bfloat16)),
                  "cudaMalloc audio_out");
        gemmBf16(d_proj, audio_proj2_w, d_audio_out, total_tokens, kAudioOutputDim, kAudioDModel);
        launchAddBias(d_audio_out, audio_proj2_b, total_tokens, kAudioOutputDim, stream);
    }

    // Run 28 text decoder layers for T tokens starting at start_pos
    void textForward(int T, int start_pos,
                     __nv_bfloat16* d_hidden,
                     __nv_bfloat16* d_norm,
                     __nv_bfloat16* d_q, __nv_bfloat16* d_k, __nv_bfloat16* d_v,
                     __nv_bfloat16* d_attn, __nv_bfloat16* d_proj,
                     __nv_bfloat16* d_gate, __nv_bfloat16* d_up) {
        for (int l = 0; l < kTextLayers; ++l) {
            const auto& lw = text_layers[l];

            // Input RMSNorm
            launchRmsNorm(d_hidden, lw.ln1_w, d_norm, T, kTextHidden, kTextRmsEps, stream);

            // QKV projections
            gemmBf16(d_norm, lw.q_w, d_q, T, kTextQHeads * kTextHeadDim, kTextHidden);
            gemmBf16(d_norm, lw.k_w, d_k, T, kTextKVHeads * kTextHeadDim, kTextHidden);
            gemmBf16(d_norm, lw.v_w, d_v, T, kTextKVHeads * kTextHeadDim, kTextHidden);

            // Fused QK-RMSNorm + RoPE + KV Cache write
            launchQkNormRopeAndCache(
                d_q, d_k, d_v, lw.q_norm_w, lw.k_norm_w,
                k_cache[l], v_cache[l],
                T, start_pos, kTextQHeads, kTextKVHeads, kTextHeadDim,
                kTextRmsEps, kTextRopeTheta, stream);

            // Causal GQA Attention
            launchCausalGqaAttention(
                d_q, k_cache[l], v_cache[l], d_attn,
                T, start_pos, kTextQHeads, kTextKVHeads, kTextHeadDim, stream);

            // Output proj + residual
            gemmBf16(d_attn, lw.o_w, d_proj, T, kTextHidden, kTextQHeads * kTextHeadDim);
            launchAddResidual(d_hidden, d_proj, T * kTextHidden, stream);

            // Post-attention RMSNorm + SwiGLU MLP + residual
            launchRmsNorm(d_hidden, lw.ln2_w, d_norm, T, kTextHidden, kTextRmsEps, stream);
            gemmBf16(d_norm, lw.gate_w, d_gate, T, kTextIntermediate, kTextHidden);
            gemmBf16(d_norm, lw.up_w, d_up, T, kTextIntermediate, kTextHidden);
            launchSwiGlu(d_gate, d_up, d_gate, T * kTextIntermediate, stream);
            gemmBf16(d_gate, lw.down_w, d_proj, T, kTextHidden, kTextIntermediate);
            launchAddResidual(d_hidden, d_proj, T * kTextHidden, stream);
        }
    }
};

Qwen3AsrEngine::Qwen3AsrEngine() = default;
Qwen3AsrEngine::~Qwen3AsrEngine() = default;

bool Qwen3AsrEngine::load(const std::string& model_dir, std::string& err, int max_new_tokens) {
    std::lock_guard<std::mutex> lock(mutex_);
    max_new_tokens_ = max_new_tokens;
    loaded_ = false;

    if (!tokenizer_.load(model_dir, err)) {
        return false;
    }

    SafetensorsLoader loader;
    if (!loader.loadDir(model_dir, err)) {
        return false;
    }

    try {
        auto impl = std::make_unique<Impl>();
        cudaCheck(cudaStreamCreate(&impl->stream), "cudaStreamCreate");
        cublasCheck(cublasCreate(&impl->cublas), "cublasCreate");
        cublasCheck(cublasSetStream(impl->cublas, impl->stream), "cublasSetStream");
        cublasCheck(cublasSetMathMode(impl->cublas, CUBLAS_DEFAULT_MATH), "cublasSetMathMode");

        // Precompute SinusoidsPositionEmbedding [kAudioMaxSourcePos, kAudioDModel]
        {
            std::vector<float> h_pe(static_cast<size_t>(kAudioMaxSourcePos) * kAudioDModel);
            const int half = kAudioDModel / 2;
            const double log_inc = std::log(10000.0) / (half - 1);
            std::vector<double> inv_ts(half);
            for (int i = 0; i < half; ++i) {
                inv_ts[i] = std::exp(-log_inc * i);
            }
            for (int pos = 0; pos < kAudioMaxSourcePos; ++pos) {
                for (int i = 0; i < half; ++i) {
                    double angle = pos * inv_ts[i];
                    h_pe[static_cast<size_t>(pos) * kAudioDModel + i] = static_cast<float>(std::sin(angle));
                    h_pe[static_cast<size_t>(pos) * kAudioDModel + half + i] = static_cast<float>(std::cos(angle));
                }
            }
            cudaCheck(cudaMalloc(&impl->audio_pos_emb, h_pe.size() * sizeof(float)), "cudaMalloc pos_emb");
            cudaCheck(cudaMemcpy(impl->audio_pos_emb, h_pe.data(), h_pe.size() * sizeof(float), cudaMemcpyHostToDevice),
                      "cudaMemcpy pos_emb");
        }

        // Load audio tower weights
        impl->conv1_w = impl->uploadBf16(loader, "thinker.audio_tower.conv2d1.weight");
        impl->conv1_b = impl->uploadBf16(loader, "thinker.audio_tower.conv2d1.bias");
        impl->conv2_w = impl->uploadBf16(loader, "thinker.audio_tower.conv2d2.weight");
        impl->conv2_b = impl->uploadBf16(loader, "thinker.audio_tower.conv2d2.bias");
        impl->conv3_w = impl->uploadBf16(loader, "thinker.audio_tower.conv2d3.weight");
        impl->conv3_b = impl->uploadBf16(loader, "thinker.audio_tower.conv2d3.bias");
        impl->conv_out_w = impl->uploadBf16(loader, "thinker.audio_tower.conv_out.weight");
        impl->audio_ln_post_w = impl->uploadBf16(loader, "thinker.audio_tower.ln_post.weight");
        impl->audio_ln_post_b = impl->uploadBf16(loader, "thinker.audio_tower.ln_post.bias");
        impl->audio_proj1_w = impl->uploadBf16(loader, "thinker.audio_tower.proj1.weight");
        impl->audio_proj1_b = impl->uploadBf16(loader, "thinker.audio_tower.proj1.bias");
        impl->audio_proj2_w = impl->uploadBf16(loader, "thinker.audio_tower.proj2.weight");
        impl->audio_proj2_b = impl->uploadBf16(loader, "thinker.audio_tower.proj2.bias");

        impl->audio_layers.resize(kAudioLayers);
        for (int l = 0; l < kAudioLayers; ++l) {
            std::string p = "thinker.audio_tower.layers." + std::to_string(l) + ".";
            auto& lw = impl->audio_layers[l];
            lw.ln1_w = impl->uploadBf16(loader, p + "self_attn_layer_norm.weight");
            lw.ln1_b = impl->uploadBf16(loader, p + "self_attn_layer_norm.bias");
            lw.q_w = impl->uploadBf16(loader, p + "self_attn.q_proj.weight");
            lw.q_b = impl->uploadBf16(loader, p + "self_attn.q_proj.bias");
            lw.k_w = impl->uploadBf16(loader, p + "self_attn.k_proj.weight");
            lw.k_b = impl->uploadBf16(loader, p + "self_attn.k_proj.bias");
            lw.v_w = impl->uploadBf16(loader, p + "self_attn.v_proj.weight");
            lw.v_b = impl->uploadBf16(loader, p + "self_attn.v_proj.bias");
            lw.o_w = impl->uploadBf16(loader, p + "self_attn.out_proj.weight");
            lw.o_b = impl->uploadBf16(loader, p + "self_attn.out_proj.bias");
            lw.ln2_w = impl->uploadBf16(loader, p + "final_layer_norm.weight");
            lw.ln2_b = impl->uploadBf16(loader, p + "final_layer_norm.bias");
            lw.fc1_w = impl->uploadBf16(loader, p + "fc1.weight");
            lw.fc1_b = impl->uploadBf16(loader, p + "fc1.bias");
            lw.fc2_w = impl->uploadBf16(loader, p + "fc2.weight");
            lw.fc2_b = impl->uploadBf16(loader, p + "fc2.bias");
        }

        // Load text decoder weights
        impl->embed_tokens_w = impl->uploadBf16(loader, "thinker.model.embed_tokens.weight");
        if (loader.has("thinker.lm_head.weight")) {
            impl->lm_head_w = impl->uploadBf16(loader, "thinker.lm_head.weight");
        } else {
            impl->lm_head_w = impl->embed_tokens_w;
        }
        impl->text_norm_w = impl->uploadBf16(loader, "thinker.model.norm.weight");

        impl->text_layers.resize(kTextLayers);
        for (int l = 0; l < kTextLayers; ++l) {
            std::string p = "thinker.model.layers." + std::to_string(l) + ".";
            auto& lw = impl->text_layers[l];
            lw.ln1_w = impl->uploadBf16(loader, p + "input_layernorm.weight");
            lw.q_w = impl->uploadBf16(loader, p + "self_attn.q_proj.weight");
            lw.k_w = impl->uploadBf16(loader, p + "self_attn.k_proj.weight");
            lw.v_w = impl->uploadBf16(loader, p + "self_attn.v_proj.weight");
            lw.o_w = impl->uploadBf16(loader, p + "self_attn.o_proj.weight");
            lw.q_norm_w = impl->uploadBf16(loader, p + "self_attn.q_norm.weight");
            lw.k_norm_w = impl->uploadBf16(loader, p + "self_attn.k_norm.weight");
            lw.ln2_w = impl->uploadBf16(loader, p + "post_attention_layernorm.weight");
            lw.gate_w = impl->uploadBf16(loader, p + "mlp.gate_proj.weight");
            lw.up_w = impl->uploadBf16(loader, p + "mlp.up_proj.weight");
            lw.down_w = impl->uploadBf16(loader, p + "mlp.down_proj.weight");
        }

        // Allocate KV cache
        const size_t kv_layer_bytes = static_cast<size_t>(kMaxSeqLen) * kTextKVHeads * kTextHeadDim * sizeof(__nv_bfloat16);
        impl->k_cache.resize(kTextLayers, nullptr);
        impl->v_cache.resize(kTextLayers, nullptr);
        for (int l = 0; l < kTextLayers; ++l) {
            cudaCheck(cudaMalloc(&impl->k_cache[l], kv_layer_bytes), "cudaMalloc k_cache");
            cudaCheck(cudaMalloc(&impl->v_cache[l], kv_layer_bytes), "cudaMalloc v_cache");
        }

        cudaCheck(cudaMalloc(&impl->d_logits, static_cast<size_t>(kTextVocabSize) * sizeof(__nv_bfloat16)),
                  "cudaMalloc logits");
        cudaCheck(cudaMalloc(&impl->d_argmax, sizeof(int)), "cudaMalloc argmax");

        impl_ = std::move(impl);
        loaded_ = true;
        return true;
    } catch (const std::exception& e) {
        err = e.what();
        return false;
    }
}

EngineResult Qwen3AsrEngine::transcribe(const std::vector<int16_t>& pcm, int sample_rate,
                                        const std::string& language) {
    EngineResult res;
    if (!loaded_ || !impl_) {
        res.error = "Model not loaded";
        return res;
    }
    if (pcm.empty()) {
        res.ok = true;
        return res;
    }

    res.audio_sec = static_cast<double>(pcm.size()) / static_cast<double>(sample_rate);
    const auto t0 = std::chrono::steady_clock::now();

    std::lock_guard<std::mutex> lock(mutex_);
    __nv_bfloat16* d_audio_embeds = nullptr;
    int* d_prompt_ids = nullptr;
    __nv_bfloat16* d_hidden = nullptr;
    __nv_bfloat16* d_norm = nullptr;
    __nv_bfloat16* d_q = nullptr;
    __nv_bfloat16* d_k = nullptr;
    __nv_bfloat16* d_v = nullptr;
    __nv_bfloat16* d_attn = nullptr;
    __nv_bfloat16* d_proj = nullptr;
    __nv_bfloat16* d_gate = nullptr;
    __nv_bfloat16* d_up = nullptr;

    auto cleanup = [&]() {
        if (d_audio_embeds) cudaFree(d_audio_embeds);
        if (d_prompt_ids) cudaFree(d_prompt_ids);
        if (d_hidden) cudaFree(d_hidden);
        if (d_norm) cudaFree(d_norm);
        if (d_q) cudaFree(d_q);
        if (d_k) cudaFree(d_k);
        if (d_v) cudaFree(d_v);
        if (d_attn) cudaFree(d_attn);
        if (d_proj) cudaFree(d_proj);
        if (d_gate) cudaFree(d_gate);
        if (d_up) cudaFree(d_up);
    };

    try {
        // 1. Compute 128-bin Whisper log-mel spectrogram on CPU
        MelSpectrogram mel = mel_.compute(pcm, sample_rate);
        if (mel.n_frames <= 0) {
            res.ok = true;
            return res;
        }

        // 2. Encode audio on GPU -> [n_audio_tokens, 2048]
        int n_audio = 0;
        impl_->encodeAudio(mel, d_audio_embeds, n_audio);

        // 3. Build prompt token IDs:
        // <|im_start|>system\n<|im_end|>\n<|im_start|>user\n<|audio_start|>[audio_pad * n_audio]<|audio_end|><|im_end|>\n<|im_start|>assistant\n
        std::vector<int> prompt_ids = {
            151644, 8948, 198, 151645, 198,
            151644, 872, 198, 151669
        };
        const int audio_start_idx = static_cast<int>(prompt_ids.size());
        prompt_ids.insert(prompt_ids.end(), n_audio, QwenTokenizer::kAudioPad);
        const std::vector<int> suffix_ids = {
            151670, 151645, 198, 151644, 77091, 198
        };
        prompt_ids.insert(prompt_ids.end(), suffix_ids.begin(), suffix_ids.end());

        if (!language.empty()) {
            auto lang_ids = tokenizer_.encodeLanguagePrefix(language);
            prompt_ids.insert(prompt_ids.end(), lang_ids.begin(), lang_ids.end());
        }

        const int T_prompt = static_cast<int>(prompt_ids.size());
        if (T_prompt + max_new_tokens_ >= kMaxSeqLen) {
            throw std::runtime_error("Audio too long for max sequence length (" + std::to_string(kMaxSeqLen) + ")");
        }

        // 4. Allocate decoder scratch buffers sized for prefill T_prompt
        cudaCheck(cudaMalloc(&d_prompt_ids, T_prompt * sizeof(int)), "cudaMalloc prompt_ids");
        cudaCheck(cudaMemcpyAsync(d_prompt_ids, prompt_ids.data(), T_prompt * sizeof(int),
                                  cudaMemcpyHostToDevice, impl_->stream), "memcpy prompt_ids");

        cudaCheck(cudaMalloc(&d_hidden, static_cast<size_t>(T_prompt) * kTextHidden * sizeof(__nv_bfloat16)), "malloc hidden");
        cudaCheck(cudaMalloc(&d_norm, static_cast<size_t>(T_prompt) * kTextHidden * sizeof(__nv_bfloat16)), "malloc norm");
        cudaCheck(cudaMalloc(&d_q, static_cast<size_t>(T_prompt) * kTextQHeads * kTextHeadDim * sizeof(__nv_bfloat16)), "malloc q");
        cudaCheck(cudaMalloc(&d_k, static_cast<size_t>(T_prompt) * kTextKVHeads * kTextHeadDim * sizeof(__nv_bfloat16)), "malloc k");
        cudaCheck(cudaMalloc(&d_v, static_cast<size_t>(T_prompt) * kTextKVHeads * kTextHeadDim * sizeof(__nv_bfloat16)), "malloc v");
        cudaCheck(cudaMalloc(&d_attn, static_cast<size_t>(T_prompt) * kTextQHeads * kTextHeadDim * sizeof(__nv_bfloat16)), "malloc attn");
        cudaCheck(cudaMalloc(&d_proj, static_cast<size_t>(T_prompt) * kTextHidden * sizeof(__nv_bfloat16)), "malloc proj");
        cudaCheck(cudaMalloc(&d_gate, static_cast<size_t>(T_prompt) * kTextIntermediate * sizeof(__nv_bfloat16)), "malloc gate");
        cudaCheck(cudaMalloc(&d_up, static_cast<size_t>(T_prompt) * kTextIntermediate * sizeof(__nv_bfloat16)), "malloc up");

        // 5. Prefill
        launchEmbedAndScatterAudio(
            d_prompt_ids, impl_->embed_tokens_w, d_audio_embeds, d_hidden,
            T_prompt, kTextHidden, audio_start_idx, n_audio, impl_->stream);

        impl_->textForward(T_prompt, 0, d_hidden, d_norm, d_q, d_k, d_v, d_attn, d_proj, d_gate, d_up);

        // Final norm & lm_head on last prompt token
        const __nv_bfloat16* last_hidden = d_hidden + static_cast<size_t>(T_prompt - 1) * kTextHidden;
        launchRmsNorm(last_hidden, impl_->text_norm_w, d_norm, 1, kTextHidden, kTextRmsEps, impl_->stream);
        impl_->gemmBf16(d_norm, impl_->lm_head_w, impl_->d_logits, 1, kTextVocabSize, kTextHidden);
        launchArgmax(impl_->d_logits, kTextVocabSize, impl_->d_argmax, impl_->stream);

        int next_token = 0;
        cudaCheck(cudaMemcpyAsync(&next_token, impl_->d_argmax, sizeof(int), cudaMemcpyDeviceToHost, impl_->stream),
                  "memcpy argmax");
        cudaCheck(cudaStreamSynchronize(impl_->stream), "sync prefill");

        // 6. Autoregressive greedy decode loop
        std::vector<int> generated;
        generated.reserve(max_new_tokens_);
        int cur_pos = T_prompt;

        for (int step = 0; step < max_new_tokens_; ++step) {
            if (next_token == QwenTokenizer::kImEnd || next_token == QwenTokenizer::kEndOfText) {
                break;
            }
            generated.push_back(next_token);

            launchEmbedSingleToken(next_token, impl_->embed_tokens_w, d_hidden, kTextHidden, impl_->stream);
            impl_->textForward(1, cur_pos, d_hidden, d_norm, d_q, d_k, d_v, d_attn, d_proj, d_gate, d_up);
            ++cur_pos;

            launchRmsNorm(d_hidden, impl_->text_norm_w, d_norm, 1, kTextHidden, kTextRmsEps, impl_->stream);
            impl_->gemmBf16(d_norm, impl_->lm_head_w, impl_->d_logits, 1, kTextVocabSize, kTextHidden);
            launchArgmax(impl_->d_logits, kTextVocabSize, impl_->d_argmax, impl_->stream);

            cudaCheck(cudaMemcpyAsync(&next_token, impl_->d_argmax, sizeof(int), cudaMemcpyDeviceToHost, impl_->stream),
                      "memcpy argmax decode");
            cudaCheck(cudaStreamSynchronize(impl_->stream), "sync decode");
        }

        cleanup();

        const std::string raw = tokenizer_.decode(generated);
        auto [det_lang, clean_text] = QwenTokenizer::parseAsrOutput(raw, language);

        const auto t1 = std::chrono::steady_clock::now();
        res.ok = true;
        res.language = det_lang;
        res.text = clean_text;
        res.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    } catch (const std::exception& e) {
        cleanup();
        res.ok = false;
        res.error = e.what();
        return res;
    }
}

}  // namespace qwen_asr
