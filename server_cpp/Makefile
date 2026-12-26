CXX := g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -MMD -MP
ENGINE_DIR := ../engine/qwen3-asr.cpp
BUILD_DIR := $(ENGINE_DIR)/build
SRC := $(ENGINE_DIR)/src
INCLUDES := -I../common -I$(ENGINE_DIR)/include -I$(SRC) -I$(ENGINE_DIR)/ggml/include -I$(ENGINE_DIR)/ggml/src -I$(ENGINE_DIR)/third_party
LDFLAGS := -L$(BUILD_DIR) -Wl,-rpath,'$$ORIGIN/../engine/qwen3-asr.cpp/build' -Wl,-rpath,/usr/lib/typevoice
LIBS := -lggml -lggml-base -lggml-cpu -lpthread

TARGET := typevoice-server
OBJS := $(addprefix .build/,typevoice_server.o persona_engine.o dictation_text.o term_corrections.o encoder_loader.o decoder_loader.o fast_asr.o audio_encoder.o mel_spectrogram.o)
all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $^ -o $@ $(LDFLAGS) $(LIBS)

.build:
	mkdir -p $@

# Apply the checked loader edits to generated sources only. Keep the upstream checkout intact.
.build/encoder_loader.cpp .build/decoder_loader.cpp .build/fast_asr.cpp &: vram_loaders.cmake $(SRC)/gguf_loader.cpp $(SRC)/text_decoder.cpp $(SRC)/qwen3_asr.cpp | .build
	cd .build && cmake -DENGINE=$(abspath $(ENGINE_DIR)) -P ../vram_loaders.cmake

vpath %.cpp . .build $(SRC)
.build/%.o: %.cpp | .build
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

.build/%.o: .build/%.cpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

test: $(TARGET) | .build
	$(CXX) -std=c++20 -I../common ../tests/semantic_tests.cpp -o .build/semantic-tests
	$(CXX) -std=c++20 -I. -I../common ../tests/correction_tests.cpp .build/term_corrections.o -o .build/correction-tests
	$(CXX) -std=c++20 -I. -I../common ../tests/dictation_tests.cpp .build/persona_engine.o .build/dictation_text.o .build/term_corrections.o -lpthread -o .build/dictation-tests
	.build/dictation-tests
	.build/semantic-tests
	.build/correction-tests
	./$(TARGET) --help

-include $(OBJS:.o=.d)
clean:
	rm -rf .build $(TARGET)

.PHONY: all clean test
