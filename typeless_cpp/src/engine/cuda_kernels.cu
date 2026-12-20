#include "cuda_kernels.cuh"

#include <cmath>
#include <cfloat>

namespace qwen_asr {

namespace {

__device__ __forceinline__ float exactGelu(float x) {
    return 0.5f * x * (1.0f + erff(x * 0.70710678118654752440f));
}

__device__ __forceinline__ float warpReduceSum(float val) {
    for (int offset = 16; offset > 0; offset >>= 1) {
        val += __shfl_xor_sync(0xffffffff, val, offset);
    }
    return val;
}

__global__ void floatToBf16Kernel(const float* __restrict__ in, __nv_bfloat16* __restrict__ out, int n) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx < n) {
        out[idx] = __float2bfloat16(in[idx]);
    }
}

__global__ void im2col3x3S2P1Kernel(const __nv_bfloat16* __restrict__ x,
                                    __nv_bfloat16* __restrict__ col,
                                    int B, int C_in, int H_in, int W_in,
                                    int H_out, int W_out) {
    int K = C_in * 9;
    int total = B * H_out * W_out * K;
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= total) return;

    int k = idx % K;
    int pos = idx / K;
    int w_out = pos % W_out;
    int tmp = pos / W_out;
    int h_out = tmp % H_out;
    int b = tmp / H_out;

    int c = k / 9;
    int rem = k % 9;
    int kh = rem / 3;
    int kw = rem % 3;

    int h_in = h_out * 2 + kh - 1;
    int w_in = w_out * 2 + kw - 1;

    __nv_bfloat16 val = __float2bfloat16(0.0f);
    if (h_in >= 0 && h_in < H_in && w_in >= 0 && w_in < W_in) {
        val = x[((b * C_in + c) * H_in + h_in) * W_in + w_in];
    }
    col[idx] = val;
}

__global__ void nhwcBiasGeluToNchwKernel(const __nv_bfloat16* __restrict__ y_nhwc,
                                         const __nv_bfloat16* __restrict__ bias,
                                         __nv_bfloat16* __restrict__ y_nchw,
                                         int B, int C, int H, int W) {
    int total = B * C * H * W;
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= total) return;

    int c = idx % C;
    int tmp = idx / C;
    int w = tmp % W;
    tmp /= W;
    int h = tmp % H;
    int b = tmp / H;

    float v = __bfloat162float(y_nhwc[idx]) + __bfloat162float(bias[c]);
    v = exactGelu(v);
    y_nchw[((b * C + c) * H + h) * W + w] = __float2bfloat16(v);
}

__global__ void nhwcBiasGeluToBtcfKernel(const __nv_bfloat16* __restrict__ y_nhwc,
                                         const __nv_bfloat16* __restrict__ bias,
                                         __nv_bfloat16* __restrict__ y_btcf,
                                         int B, int C, int F, int T) {
    int total = B * F * T * C;
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= total) return;

    // y_nhwc is [B, F, T, C]
    int c = idx % C;
    int tmp = idx / C;
    int t = tmp % T;
    tmp /= T;
    int f = tmp % F;
    int b = tmp / F;

    float v = __bfloat162float(y_nhwc[idx]) + __bfloat162float(bias[c]);
    v = exactGelu(v);
    // y_btcf is [B, T, C, F]
    y_btcf[((b * T + t) * C + c) * F + f] = __float2bfloat16(v);
}

__global__ void audioPosEmbAndPackKernel(const __nv_bfloat16* __restrict__ conv_out,
                                         const float* __restrict__ pos_emb,
                                         const int* __restrict__ chunk_valid_lens,
                                         const int* __restrict__ chunk_offsets,
                                         __nv_bfloat16* __restrict__ out,
                                         int B, int T_out, int D) {
    int b = blockIdx.y;
    int t = blockIdx.x;
    if (b >= B || t >= chunk_valid_lens[b]) return;

    int out_row = chunk_offsets[b] + t;
    const __nv_bfloat16* src = conv_out + (static_cast<size_t>(b) * T_out + t) * D;
    const float* pe = pos_emb + static_cast<size_t>(t) * D;
    __nv_bfloat16* dst = out + static_cast<size_t>(out_row) * D;

    for (int d = threadIdx.x; d < D; d += blockDim.x) {
        float v = __bfloat162float(src[d]) + pe[d];
        dst[d] = __float2bfloat16(v);
    }
}

__global__ void layerNormKernel(const __nv_bfloat16* __restrict__ x,
                                const __nv_bfloat16* __restrict__ weight,
                                const __nv_bfloat16* __restrict__ bias,
                                __nv_bfloat16* __restrict__ out,
                                int cols, float eps) {
    int row = blockIdx.x;
    const __nv_bfloat16* rx = x + static_cast<size_t>(row) * cols;
    __nv_bfloat16* ro = out + static_cast<size_t>(row) * cols;

    __shared__ float s_sum[32];
    __shared__ float s_sq[32];

    float local_sum = 0.0f;
    float local_sq = 0.0f;
    for (int c = threadIdx.x; c < cols; c += blockDim.x) {
        float v = __bfloat162float(rx[c]);
        local_sum += v;
        local_sq += v * v;
    }

    local_sum = warpReduceSum(local_sum);
    local_sq = warpReduceSum(local_sq);
    int lane = threadIdx.x & 31;
    int wid = threadIdx.x >> 5;
    if (lane == 0) {
        s_sum[wid] = local_sum;
        s_sq[wid] = local_sq;
    }
    __syncthreads();

    int n_warps = blockDim.x >> 5;
    if (wid == 0) {
        float v_sum = (lane < n_warps) ? s_sum[lane] : 0.0f;
        float v_sq = (lane < n_warps) ? s_sq[lane] : 0.0f;
        v_sum = warpReduceSum(v_sum);
        v_sq = warpReduceSum(v_sq);
        if (lane == 0) {
            float mean = v_sum / static_cast<float>(cols);
            float var = v_sq / static_cast<float>(cols) - mean * mean;
            s_sum[0] = mean;
            s_sq[0] = rsqrtf(fmaxf(var, 0.0f) + eps);
        }
    }
    __syncthreads();

    float mean = s_sum[0];
    float inv_std = s_sq[0];
    for (int c = threadIdx.x; c < cols; c += blockDim.x) {
        float v = (__bfloat162float(rx[c]) - mean) * inv_std;
        v = v * __bfloat162float(weight[c]) + __bfloat162float(bias[c]);
        ro[c] = __float2bfloat16(v);
    }
}

__global__ void addBiasKernel(__nv_bfloat16* __restrict__ x,
                              const __nv_bfloat16* __restrict__ bias,
                              int rows, int cols) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    int total = rows * cols;
    if (idx < total) {
        int c = idx % cols;
        x[idx] = __float2bfloat16(__bfloat162float(x[idx]) + __bfloat162float(bias[c]));
    }
}

__global__ void addBiasGeluKernel(__nv_bfloat16* __restrict__ x,
                                  const __nv_bfloat16* __restrict__ bias,
                                  int rows, int cols) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    int total = rows * cols;
    if (idx < total) {
        int c = idx % cols;
        float v = __bfloat162float(x[idx]) + __bfloat162float(bias[c]);
        x[idx] = __float2bfloat16(exactGelu(v));
    }
}

__global__ void addResidualKernel(__nv_bfloat16* __restrict__ dst,
                                  const __nv_bfloat16* __restrict__ src,
                                  int n) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx < n) {
        dst[idx] = __float2bfloat16(__bfloat162float(dst[idx]) + __bfloat162float(src[idx]));
    }
}

// Audio encoder windowed attention: 1 block per (q_pos, head), 64 threads (1 per head_dim=64)
__global__ void audioWindowedAttnKernel(const __nv_bfloat16* __restrict__ Q,
                                        const __nv_bfloat16* __restrict__ K,
                                        const __nv_bfloat16* __restrict__ V,
                                        __nv_bfloat16* __restrict__ O,
                                        int T, int n_heads, int head_dim, int window_size) {
    int q_pos = blockIdx.x;
    int h = blockIdx.y;
    int d = threadIdx.x;
    if (q_pos >= T || h >= n_heads || d >= head_dim) return;

    int D = n_heads * head_dim;
    int w_start = (q_pos / window_size) * window_size;
    int w_end = w_start + window_size;
    if (w_end > T) w_end = T;

    float scale = rsqrtf(static_cast<float>(head_dim));
    float q_val = __bfloat162float(Q[static_cast<size_t>(q_pos) * D + h * head_dim + d]);

    __shared__ float s_warp[4];
    __shared__ float s_score;
    int lane = d & 31;
    int wid = d >> 5;
    int n_warps = head_dim >> 5;  // 2 for head_dim=64

    float m_val = -FLT_MAX;
    float l_val = 0.0f;
    float acc = 0.0f;

    for (int k_pos = w_start; k_pos < w_end; ++k_pos) {
        size_t kv_off = static_cast<size_t>(k_pos) * D + h * head_dim + d;
        float k_val = __bfloat162float(K[kv_off]);
        float prod = warpReduceSum(q_val * k_val);
        if (lane == 0) s_warp[wid] = prod;
        __syncthreads();
        if (d == 0) {
            float sum = 0.0f;
            for (int i = 0; i < n_warps; ++i) sum += s_warp[i];
            s_score = sum * scale;
        }
        __syncthreads();

        float score = s_score;
        float m_new = fmaxf(m_val, score);
        float alpha = (m_val == -FLT_MAX) ? 0.0f : expf(m_val - m_new);
        float p = expf(score - m_new);
        float v_val = __bfloat162float(V[kv_off]);

        acc = acc * alpha + p * v_val;
        l_val = l_val * alpha + p;
        m_val = m_new;
    }

    O[static_cast<size_t>(q_pos) * D + h * head_dim + d] =
        __float2bfloat16(l_val > 0.0f ? acc / l_val : 0.0f);
}

__global__ void rmsNormKernel(const __nv_bfloat16* __restrict__ x,
                              const __nv_bfloat16* __restrict__ weight,
                              __nv_bfloat16* __restrict__ out,
                              int cols, float eps) {
    int row = blockIdx.x;
    const __nv_bfloat16* rx = x + static_cast<size_t>(row) * cols;
    __nv_bfloat16* ro = out + static_cast<size_t>(row) * cols;

    __shared__ float s_sq[32];
    float local_sq = 0.0f;
    for (int c = threadIdx.x; c < cols; c += blockDim.x) {
        float v = __bfloat162float(rx[c]);
        local_sq += v * v;
    }
    local_sq = warpReduceSum(local_sq);
    int lane = threadIdx.x & 31;
    int wid = threadIdx.x >> 5;
    if (lane == 0) s_sq[wid] = local_sq;
    __syncthreads();

    int n_warps = blockDim.x >> 5;
    if (wid == 0) {
        float v = (lane < n_warps) ? s_sq[lane] : 0.0f;
        v = warpReduceSum(v);
        if (lane == 0) {
            s_sq[0] = rsqrtf(v / static_cast<float>(cols) + eps);
        }
    }
    __syncthreads();

    float inv_rms = s_sq[0];
    for (int c = threadIdx.x; c < cols; c += blockDim.x) {
        float v = __bfloat162float(rx[c]) * inv_rms * __bfloat162float(weight[c]);
        ro[c] = __float2bfloat16(v);
    }
}

// Grid: (T, n_q_heads + n_kv_heads), blockDim.x = head_dim (128)
__global__ void qkNormRopeAndCacheKernel(
    __nv_bfloat16* __restrict__ Q,
    const __nv_bfloat16* __restrict__ K,
    const __nv_bfloat16* __restrict__ V,
    const __nv_bfloat16* __restrict__ q_norm_w,
    const __nv_bfloat16* __restrict__ k_norm_w,
    __nv_bfloat16* __restrict__ k_cache,
    __nv_bfloat16* __restrict__ v_cache,
    int T, int start_pos, int n_q_heads, int n_kv_heads, int head_dim,
    float eps, float rope_theta) {
    int t = blockIdx.x;
    int h_global = blockIdx.y;
    int d = threadIdx.x;
    if (t >= T || d >= head_dim) return;

    int pos = start_pos + t;
    int half = head_dim >> 1;
    int lane = d & 31;
    int wid = d >> 5;
    int n_warps = head_dim >> 5;  // 4 for head_dim=128

    __shared__ float s_warp[8];
    __shared__ float s_norm[128];

    bool is_q = (h_global < n_q_heads);
    int h = is_q ? h_global : (h_global - n_q_heads);

    const __nv_bfloat16* src_ptr = nullptr;
    const __nv_bfloat16* norm_w = nullptr;
    __nv_bfloat16* dst_ptr = nullptr;

    if (is_q) {
        size_t off = (static_cast<size_t>(t) * n_q_heads + h) * head_dim;
        src_ptr = Q + off;
        dst_ptr = Q + off;
        norm_w = q_norm_w;
    } else {
        size_t src_off = (static_cast<size_t>(t) * n_kv_heads + h) * head_dim;
        size_t cache_off = (static_cast<size_t>(pos) * n_kv_heads + h) * head_dim;
        src_ptr = K + src_off;
        dst_ptr = k_cache + cache_off;
        norm_w = k_norm_w;
        // Also copy V to v_cache
        v_cache[cache_off + d] = V[src_off + d];
    }

    float val = __bfloat162float(src_ptr[d]);
    float sq = warpReduceSum(val * val);
    if (lane == 0) s_warp[wid] = sq;
    __syncthreads();

    if (wid == 0) {
        float s = (lane < n_warps) ? s_warp[lane] : 0.0f;
        s = warpReduceSum(s);
        if (lane == 0) s_warp[0] = rsqrtf(s / static_cast<float>(head_dim) + eps);
    }
    __syncthreads();

    float inv_rms = s_warp[0];
    s_norm[d] = val * inv_rms * __bfloat162float(norm_w[d]);
    __syncthreads();

    // Standard NeoX / Qwen RoPE: rotate_half(x) = (-x[half:], x[:half])
    int i = (d < half) ? d : (d - half);
    double inv_freq = 1.0 / pow(static_cast<double>(rope_theta), static_cast<double>(2 * i) / static_cast<double>(head_dim));
    double angle = static_cast<double>(pos) * inv_freq;
    float c = static_cast<float>(cos(angle));
    float s = static_cast<float>(sin(angle));

    float out_val;
    if (d < half) {
        out_val = s_norm[d] * c - s_norm[d + half] * s;
    } else {
        out_val = s_norm[d] * c + s_norm[d - half] * s;
    }
    dst_ptr[d] = __float2bfloat16(out_val);
}

// Grid: (T, n_q_heads), blockDim.x = head_dim (128)
__global__ void causalGqaAttnKernel(const __nv_bfloat16* __restrict__ Q,
                                    const __nv_bfloat16* __restrict__ k_cache,
                                    const __nv_bfloat16* __restrict__ v_cache,
                                    __nv_bfloat16* __restrict__ O,
                                    int T, int start_pos, int n_q_heads, int n_kv_heads, int head_dim) {
    int t = blockIdx.x;
    int qh = blockIdx.y;
    int d = threadIdx.x;
    if (t >= T || qh >= n_q_heads || d >= head_dim) return;

    int group_size = n_q_heads / n_kv_heads;
    int kvh = qh / group_size;
    int max_k = start_pos + t + 1;

    float scale = rsqrtf(static_cast<float>(head_dim));
    size_t q_off = (static_cast<size_t>(t) * n_q_heads + qh) * head_dim + d;
    float q_val = __bfloat162float(Q[q_off]);

    __shared__ float s_warp[8];
    __shared__ float s_score;
    int lane = d & 31;
    int wid = d >> 5;
    int n_warps = head_dim >> 5;  // 4 for head_dim=128

    float m_val = -FLT_MAX;
    float l_val = 0.0f;
    float acc = 0.0f;

    for (int k_pos = 0; k_pos < max_k; ++k_pos) {
        size_t kv_off = (static_cast<size_t>(k_pos) * n_kv_heads + kvh) * head_dim + d;
        float k_val = __bfloat162float(k_cache[kv_off]);
        float prod = warpReduceSum(q_val * k_val);
        if (lane == 0) s_warp[wid] = prod;
        __syncthreads();
        if (d == 0) {
            float sum = 0.0f;
            for (int i = 0; i < n_warps; ++i) sum += s_warp[i];
            s_score = sum * scale;
        }
        __syncthreads();

        float score = s_score;
        float m_new = fmaxf(m_val, score);
        float alpha = (m_val == -FLT_MAX) ? 0.0f : expf(m_val - m_new);
        float p = expf(score - m_new);
        float v_val = __bfloat162float(v_cache[kv_off]);

        acc = acc * alpha + p * v_val;
        l_val = l_val * alpha + p;
        m_val = m_new;
    }

    O[q_off] = __float2bfloat16(l_val > 0.0f ? acc / l_val : 0.0f);
}

__global__ void swiGluKernel(const __nv_bfloat16* __restrict__ gate,
                             const __nv_bfloat16* __restrict__ up,
                             __nv_bfloat16* __restrict__ out,
                             int n) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx < n) {
        float g = __bfloat162float(gate[idx]);
        float u = __bfloat162float(up[idx]);
        float silu = g / (1.0f + expf(-g));
        out[idx] = __float2bfloat16(silu * u);
    }
}

__global__ void embedAndScatterAudioKernel(const int* __restrict__ token_ids,
                                           const __nv_bfloat16* __restrict__ embed_table,
                                           const __nv_bfloat16* __restrict__ audio_embeds,
                                           __nv_bfloat16* __restrict__ out,
                                           int T, int hidden_size,
                                           int audio_start_idx, int n_audio) {
    int t = blockIdx.x;
    if (t >= T) return;

    const __nv_bfloat16* src = nullptr;
    if (t >= audio_start_idx && t < audio_start_idx + n_audio) {
        src = audio_embeds + static_cast<size_t>(t - audio_start_idx) * hidden_size;
    } else {
        int id = token_ids[t];
        src = embed_table + static_cast<size_t>(id) * hidden_size;
    }
    __nv_bfloat16* dst = out + static_cast<size_t>(t) * hidden_size;
    for (int d = threadIdx.x; d < hidden_size; d += blockDim.x) {
        dst[d] = src[d];
    }
}

__global__ void embedSingleTokenKernel(int token_id,
                                       const __nv_bfloat16* __restrict__ embed_table,
                                       __nv_bfloat16* __restrict__ out,
                                       int hidden_size) {
    int d = blockIdx.x * blockDim.x + threadIdx.x;
    if (d < hidden_size) {
        out[d] = embed_table[static_cast<size_t>(token_id) * hidden_size + d];
    }
}

__global__ void argmaxKernel(const __nv_bfloat16* __restrict__ logits,
                             int vocab_size, int* __restrict__ out_idx) {
    __shared__ float s_val[256];
    __shared__ int s_idx[256];

    float best_v = -FLT_MAX;
    int best_i = 0;
    for (int i = threadIdx.x; i < vocab_size; i += blockDim.x) {
        float v = __bfloat162float(logits[i]);
        if (v > best_v) {
            best_v = v;
            best_i = i;
        }
    }
    s_val[threadIdx.x] = best_v;
    s_idx[threadIdx.x] = best_i;
    __syncthreads();

    for (int stride = blockDim.x / 2; stride > 0; stride >>= 1) {
        if (threadIdx.x < stride) {
            if (s_val[threadIdx.x + stride] > s_val[threadIdx.x]) {
                s_val[threadIdx.x] = s_val[threadIdx.x + stride];
                s_idx[threadIdx.x] = s_idx[threadIdx.x + stride];
            }
        }
        __syncthreads();
    }
    if (threadIdx.x == 0) {
        *out_idx = s_idx[0];
    }
}

}  // namespace

void launchFloatToBf16(const float* in, __nv_bfloat16* out, int n, cudaStream_t stream) {
    int threads = 256;
    int blocks = (n + threads - 1) / threads;
    floatToBf16Kernel<<<blocks, threads, 0, stream>>>(in, out, n);
}

void launchIm2Col3x3S2P1(const __nv_bfloat16* x, __nv_bfloat16* col,
                         int B, int C_in, int H_in, int W_in,
                         cudaStream_t stream) {
    int H_out = (H_in + 1) / 2;
    int W_out = (W_in + 1) / 2;
    int total = B * H_out * W_out * C_in * 9;
    int threads = 256;
    int blocks = (total + threads - 1) / threads;
    im2col3x3S2P1Kernel<<<blocks, threads, 0, stream>>>(x, col, B, C_in, H_in, W_in, H_out, W_out);
}

void launchNhwcBiasGeluToNchw(const __nv_bfloat16* y_nhwc, const __nv_bfloat16* bias,
                              __nv_bfloat16* y_nchw,
                              int B, int C, int H, int W,
                              cudaStream_t stream) {
    int total = B * C * H * W;
    int threads = 256;
    int blocks = (total + threads - 1) / threads;
    nhwcBiasGeluToNchwKernel<<<blocks, threads, 0, stream>>>(y_nhwc, bias, y_nchw, B, C, H, W);
}

void launchNhwcBiasGeluToBtcf(const __nv_bfloat16* y_nhwc, const __nv_bfloat16* bias,
                              __nv_bfloat16* y_btcf,
                              int B, int C, int F, int T,
                              cudaStream_t stream) {
    int total = B * C * F * T;
    int threads = 256;
    int blocks = (total + threads - 1) / threads;
    nhwcBiasGeluToBtcfKernel<<<blocks, threads, 0, stream>>>(y_nhwc, bias, y_btcf, B, C, F, T);
}

void launchAudioPosEmbAndPack(const __nv_bfloat16* conv_out, const float* pos_emb,
                              const int* chunk_valid_lens, const int* chunk_offsets,
                              __nv_bfloat16* out,
                              int B, int T_out, int D,
                              cudaStream_t stream) {
    dim3 grid(T_out, B);
    audioPosEmbAndPackKernel<<<grid, 256, 0, stream>>>(
        conv_out, pos_emb, chunk_valid_lens, chunk_offsets, out, B, T_out, D);
}

void launchLayerNorm(const __nv_bfloat16* x, const __nv_bfloat16* weight, const __nv_bfloat16* bias,
                     __nv_bfloat16* out, int rows, int cols, float eps,
                     cudaStream_t stream) {
    layerNormKernel<<<rows, 256, 0, stream>>>(x, weight, bias, out, cols, eps);
}

void launchAddBias(__nv_bfloat16* x, const __nv_bfloat16* bias, int rows, int cols,
                   cudaStream_t stream) {
    int total = rows * cols;
    int threads = 256;
    int blocks = (total + threads - 1) / threads;
    addBiasKernel<<<blocks, threads, 0, stream>>>(x, bias, rows, cols);
}

void launchAddBiasGelu(__nv_bfloat16* x, const __nv_bfloat16* bias, int rows, int cols,
                       cudaStream_t stream) {
    int total = rows * cols;
    int threads = 256;
    int blocks = (total + threads - 1) / threads;
    addBiasGeluKernel<<<blocks, threads, 0, stream>>>(x, bias, rows, cols);
}

void launchAddResidual(__nv_bfloat16* dst, const __nv_bfloat16* src, int n,
                       cudaStream_t stream) {
    int threads = 256;
    int blocks = (n + threads - 1) / threads;
    addResidualKernel<<<blocks, threads, 0, stream>>>(dst, src, n);
}

void launchAudioWindowedAttention(const __nv_bfloat16* Q, const __nv_bfloat16* K, const __nv_bfloat16* V,
                                  __nv_bfloat16* O, int T, int n_heads, int head_dim, int window_size,
                                  cudaStream_t stream) {
    dim3 grid(T, n_heads);
    audioWindowedAttnKernel<<<grid, head_dim, 0, stream>>>(
        Q, K, V, O, T, n_heads, head_dim, window_size);
}

void launchRmsNorm(const __nv_bfloat16* x, const __nv_bfloat16* weight,
                   __nv_bfloat16* out, int rows, int cols, float eps,
                   cudaStream_t stream) {
    rmsNormKernel<<<rows, 256, 0, stream>>>(x, weight, out, cols, eps);
}

void launchQkNormRopeAndCache(
    __nv_bfloat16* Q, const __nv_bfloat16* K, const __nv_bfloat16* V,
    const __nv_bfloat16* q_norm_w, const __nv_bfloat16* k_norm_w,
    __nv_bfloat16* k_cache, __nv_bfloat16* v_cache,
    int T, int start_pos, int n_q_heads, int n_kv_heads, int head_dim,
    float eps, float rope_theta,
    cudaStream_t stream) {
    dim3 grid(T, n_q_heads + n_kv_heads);
    qkNormRopeAndCacheKernel<<<grid, head_dim, 0, stream>>>(
        Q, K, V, q_norm_w, k_norm_w, k_cache, v_cache,
        T, start_pos, n_q_heads, n_kv_heads, head_dim, eps, rope_theta);
}

void launchCausalGqaAttention(
    const __nv_bfloat16* Q,
    const __nv_bfloat16* k_cache, const __nv_bfloat16* v_cache,
    __nv_bfloat16* O,
    int T, int start_pos, int n_q_heads, int n_kv_heads, int head_dim,
    cudaStream_t stream) {
    dim3 grid(T, n_q_heads);
    causalGqaAttnKernel<<<grid, head_dim, 0, stream>>>(
        Q, k_cache, v_cache, O, T, start_pos, n_q_heads, n_kv_heads, head_dim);
}

void launchSwiGlu(const __nv_bfloat16* gate, const __nv_bfloat16* up,
                  __nv_bfloat16* out, int n, cudaStream_t stream) {
    int threads = 256;
    int blocks = (n + threads - 1) / threads;
    swiGluKernel<<<blocks, threads, 0, stream>>>(gate, up, out, n);
}

void launchEmbedAndScatterAudio(
    const int* token_ids, const __nv_bfloat16* embed_table,
    const __nv_bfloat16* audio_embeds, __nv_bfloat16* out,
    int T, int hidden_size, int audio_start_idx, int n_audio,
    cudaStream_t stream) {
    embedAndScatterAudioKernel<<<T, 256, 0, stream>>>(
        token_ids, embed_table, audio_embeds, out, T, hidden_size, audio_start_idx, n_audio);
}

void launchEmbedSingleToken(
    int token_id, const __nv_bfloat16* embed_table,
    __nv_bfloat16* out, int hidden_size, cudaStream_t stream) {
    int threads = 256;
    int blocks = (hidden_size + threads - 1) / threads;
    embedSingleTokenKernel<<<blocks, threads, 0, stream>>>(token_id, embed_table, out, hidden_size);
}

void launchArgmax(const __nv_bfloat16* logits, int vocab_size, int* d_out_idx,
                  cudaStream_t stream) {
    argmaxKernel<<<1, 256, 0, stream>>>(logits, vocab_size, d_out_idx);
}

}  // namespace qwen_asr
