# Keep the upstream checkout intact. Fail closed if the upload path changes:
# the fallback CPU/host buffers point into the mapping for their lifetime.
function(typevoice_vram_loader source model)
    set(input "${${source}}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(READ "${input}" code)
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
