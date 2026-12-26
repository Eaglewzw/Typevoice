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

# Use a vectorized, order-preserving maximum search when downloading logits.
# Keep the same sampler interface and the upstream CPU build intact.
function(typevoice_sampler source)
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
    set(output "${CMAKE_CURRENT_BINARY_DIR}/fast_asr.cpp")
    file(CONFIGURE OUTPUT "${output}" CONTENT "#include \"asr_argmax.h\"\n@code@" @ONLY)
    set(${source} "${output}" PARENT_SCOPE)
endfunction()

set(encoder_loader "${ENGINE}/src/gguf_loader.cpp")
set(decoder_loader "${ENGINE}/src/text_decoder.cpp")
set(asr_source "${ENGINE}/src/qwen3_asr.cpp")
typevoice_vram_loader(encoder_loader model)
typevoice_vram_loader(decoder_loader model_)
typevoice_sampler(asr_source)
