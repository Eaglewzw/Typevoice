cmake_minimum_required(VERSION 3.18)
# Keep the upstream checkout intact. Fail closed if the upload path changes:
# the fallback CPU/host buffers point into the mapping for their lifetime.
function(typevoice_vram_loader source model)
    set(input "${${source}}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(READ "${input}" code)
    if(source STREQUAL "encoder_loader")
        # The combined GGUF also contains the text decoder. The pinned
        # encoder would otherwise allocate and upload every tensor, even
        # treating some blk.* weights as if they had audio dimensions.
        # Skip decoder names before ggml_new_tensor; the upload loop already
        # skips names absent from model.tensors. Leave unknown names alone.
        set(type_lookup "ggml_type type = gguf_get_tensor_type(ctx, i);")
        string(FIND "${code}" "${type_lookup}" first_type)
        string(FIND "${code}" "${type_lookup}" last_type REVERSE)
        if(first_type EQUAL -1 OR NOT first_type EQUAL last_type)
            message(FATAL_ERROR "Check encoder tensor creation in ${input} before filtering decoder weights")
        endif()
        set(filter [=[if (strncmp(name, "blk.", 4) == 0 ||
            strcmp(name, "token_embd.weight") == 0 ||
            strcmp(name, "output.weight") == 0 ||
            strcmp(name, "output_norm.weight") == 0) {
            continue;
        }]=])
        string(REPLACE "${type_lookup}" "${filter}\n        ${type_lookup}" code "${code}")
    endif()
    set(upload "ggml_backend_tensor_set(it->second, data_base + offset, 0, ggml_nbytes(it->second));
            }
            ggml_backend_free(backend);
            return true;")
    string(FIND "${code}" "${upload}" first)
    string(FIND "${code}" "${upload}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "Check the GPU upload path in ${input} before releasing its GGUF mapping")
    endif()
    # ggml_backend_tensor_set is synchronous. No CPU tensor references the
    # mapping in this branch, and unmap_file clears the view and its handle.
    string(REPLACE "return true;" "unmap_file(${model}.mmap);\n            return true;" release "${upload}")
    string(REPLACE "${upload}" "${release}" code "${code}")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${source}.cpp")
    file(CONFIGURE OUTPUT "${output}" CONTENT "@code@" @ONLY)
    set(${source} "${output}" PARENT_SCOPE)
endfunction()

# Refuse to silently build a partially patched decoder after an engine update.
function(replace_once marker replacement)
    string(FIND "${code}" "${marker}" first)
    string(FIND "${code}" "${marker}" last REVERSE)
    if(first LESS 0 OR NOT first EQUAL last)
        message(FATAL_ERROR "Review Qwen3-ASR integration at: ${marker}")
    endif()
    string(REPLACE "${marker}" "${replacement}" changed "${code}")
    set(code "${changed}" PARENT_SCOPE)
endfunction()

# Use a vectorized, order-preserving maximum search when downloading logits.
# Keep the same sampler interface and the upstream CPU build intact.
function(typevoice_sampler source)
    file(READ "${ENGINE}/include/qwen3_asr.h" code)
    replace_once([=[std::string language = "";]=] [=[std::string language = "";
    std::vector<int32_t> context_tokens;
    int32_t beam_size = 3;]=])
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/qwen3_asr.h" CONTENT "@code@" @ONLY)

    set(input "${${source}}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(READ "${input}" code)
    set(signature "int32_t Qwen3ASR::sample_greedy(const float * logits, int32_t vocab_size) {")
    string(FIND "${code}" "${signature}" start)
    string(FIND "${code}" "    return max_idx;\n}" finish)
    if(start LESS 0 OR finish LESS_EQUAL start)
        message(FATAL_ERROR "Check the pinned ASR greedy sampler in ${input}")
    endif()
    math(EXPR length "${finish} - ${start}")
    string(SUBSTRING "${code}" ${start} ${length} body)
    string(REPLACE "${body}    return max_idx;" "${signature}\n    return typevoice::best_token(logits, vocab_size);" code "${code}")
    # The stock template has an empty system turn, ignores language, and
    # assumes exactly two language tokens (Cantonese alone takes two).
    replace_once("build_input_tokens(n_audio_frames, params.language);"
        [=[build_input_tokens(n_audio_frames, params.language);
    const bool forced = typevoice::apply_asr_prompt(input_tokens, params.context_tokens, params.language);]=])
    replace_once("int32_t audio_start_pos = 9;"
        [=[auto pad = std::find(input_tokens.begin(), input_tokens.end(), cfg.audio_pad_token_id);
    if (pad == input_tokens.end() || input_tokens.end() - pad < n_audio_frames) {
        error_msg_ = "Missing audio placeholder";
        return false;
    }
    int32_t audio_start_pos = static_cast<int32_t>(pad - input_tokens.begin());]=])
    replace_once([=[const size_t text_start = std::min<size_t>(output_tokens.size(), 2);  // remove language prefix tokens
    std::vector text_tokens(output_tokens.begin() + text_start, output_tokens.end());
    result.text = decoder_.decode_tokens(text_tokens);
    if (output_tokens.size() >= 2) {
        result.language = decoder_.decode_token(output_tokens[1]);
    }]=] [=[const auto prefix = typevoice::asr_prefix(output_tokens, forced);
    result.text = decoder_.decode_tokens({output_tokens.begin() + prefix.text_start, output_tokens.end()});
    if (forced) result.language = params.language;
    else if (prefix.language_end > 1)
        result.language = decoder_.decode_tokens({output_tokens.begin() + 1, output_tokens.begin() + prefix.language_end});]=])
    # TextDecoder already supports multi-token causal forward at an explicit
    # n_past. Overwrite only the uncommitted suffix in its existing KV buffer.
    replace_once("int32_t n_ctx_needed = input_tokens.size() + params.max_tokens;"
        [=[if (params.max_tokens < 1 || input_tokens.size() > size_t(INT32_MAX - params.max_tokens)) {
        error_msg_ = "Invalid ASR context length";
        return false;
    }
    int32_t n_ctx_needed = static_cast<int32_t>(input_tokens.size()) + params.max_tokens;]=])
    replace_once("int32_t next_token = sample_greedy(logits.data(), vocab_size);"
        [=[if (params.beam_size != 1) {
        auto forward = [&](const std::vector<int32_t>& tokens, int offset, std::vector<float>& out) {
            return decoder_.forward(tokens.data(), static_cast<int>(tokens.size()), offset, out);
        };
        auto progress = [&](int used, int limit) {
            if (progress_callback_) progress_callback_(used, limit);
        };
        if (!typevoice::decode_beam(logits, n_input, params.max_tokens, cfg.eos_token_id,
                                    params.beam_size, output_tokens, forward, progress)) {
            error_msg_ = "Beam decoding failed: " + decoder_.get_error();
            return false;
        }
        return true;
    }
    int32_t next_token = sample_greedy(logits.data(), vocab_size);]=])
    set(output "${CMAKE_CURRENT_BINARY_DIR}/fast_asr.cpp")
    file(CONFIGURE OUTPUT "${output}" CONTENT "#include \"asr_beam.h\"\n#include \"asr_prompt.h\"\n@code@" @ONLY)
    set(${source} "${output}" PARENT_SCOPE)
endfunction()

set(encoder_loader "${ENGINE}/src/gguf_loader.cpp")
set(decoder_loader "${ENGINE}/src/text_decoder.cpp")
set(asr_source "${ENGINE}/src/qwen3_asr.cpp")
typevoice_vram_loader(encoder_loader model)
typevoice_vram_loader(decoder_loader model_)
typevoice_sampler(asr_source)
