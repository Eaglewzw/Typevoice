CXX := g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -MMD -MP
ENGINE_DIR := ../engine/qwen3-asr.cpp
BUILD_DIR := $(ENGINE_DIR)/build
SRC := $(ENGINE_DIR)/src
INCLUDES := -I.build -I. -I../common -I$(ENGINE_DIR)/include -I$(SRC) -I$(ENGINE_DIR)/ggml/include -isystem $(ENGINE_DIR)/ggml/src -I$(ENGINE_DIR)/third_party
# Keep the pinned GGML libraries together even when another app (e.g.
# Ollama) exports an incompatible libggml.so.0 via LD_LIBRARY_PATH.
LDFLAGS := -L$(BUILD_DIR) -Wl,--disable-new-dtags,-rpath,'$$ORIGIN/../engine/qwen3-asr.cpp/build:$$ORIGIN/../lib/typevoice'
LIBS := -lggml -lggml-base -lggml-cpu -lpthread
# The GGML build can have an absolute RUNPATH from a previous checkout.
# Only link CUDA directly when GGML itself was built against it.
ifneq ($(shell readelf -d $(BUILD_DIR)/libggml.so 2>/dev/null | grep 'NEEDED.*libggml-cuda\.so'),)
GPU_LIBS := -Wl,--no-as-needed -lggml-cuda -Wl,--as-needed
endif

TARGET := typevoice-server
OBJS := $(addprefix .build/,typevoice_server.o asr_prompt.o persona_engine.o polish_layout.o dictation_text.o term_corrections.o encoder_loader.o decoder_loader.o fast_asr.o audio_encoder.o mel_spectrogram.o)
all: $(TARGET)

$(TARGET): $(OBJS) Makefile
	$(CXX) $(OBJS) -o $@ $(LDFLAGS) $(LIBS) $(GPU_LIBS)

.build:
	mkdir -p $@

# Apply the checked loader edits to generated sources only. Keep the upstream checkout intact.
.build/encoder_loader.cpp .build/decoder_loader.cpp .build/fast_asr.cpp .build/qwen3_asr.h &: vram_loaders.cmake $(SRC)/gguf_loader.cpp $(SRC)/text_decoder.cpp $(SRC)/qwen3_asr.cpp $(ENGINE_DIR)/include/qwen3_asr.h | .build
	cd .build && cmake -DENGINE=$(abspath $(ENGINE_DIR)) -P ../vram_loaders.cmake

.build/typevoice_server.o .build/fast_asr.o: .build/qwen3_asr.h

vpath %.cpp . .build $(SRC)
.build/%.o: %.cpp | .build
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

.build/%.o: .build/%.cpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

test: $(TARGET) | .build
	$(CXX) -std=c++20 -Wall -Wextra $(INCLUDES) ../tests/asr_tests.cpp .build/asr_prompt.o .build/persona_engine.o .build/polish_layout.o .build/dictation_text.o .build/term_corrections.o $(LDFLAGS) -Wl,-rpath,'$$ORIGIN/../../engine/qwen3-asr.cpp/build' $(LIBS) -o .build/asr-tests
	$(CXX) -std=c++20 -I../common ../tests/semantic_tests.cpp -o .build/semantic-tests
	$(CXX) -std=c++20 -I. -I../common ../tests/correction_tests.cpp .build/term_corrections.o -o .build/correction-tests
	$(CXX) -std=c++20 -I. -I../common ../tests/dictation_tests.cpp .build/persona_engine.o .build/polish_layout.o .build/dictation_text.o .build/term_corrections.o -lpthread -o .build/dictation-tests
	.build/asr-tests
	.build/dictation-tests
	.build/semantic-tests
	.build/correction-tests
	./$(TARGET) --help

-include $(OBJS:.o=.d)
clean:
	rm -rf .build $(TARGET)

.PHONY: all clean test
