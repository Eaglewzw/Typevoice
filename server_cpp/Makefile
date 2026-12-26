CXX := g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra
ENGINE_DIR := ../engine/qwen3-asr.cpp
BUILD_DIR := $(ENGINE_DIR)/build

INCLUDES := -I$(ENGINE_DIR)/include -I$(ENGINE_DIR)/src -I$(ENGINE_DIR)/ggml/include -I$(ENGINE_DIR)/third_party
LDFLAGS := -L$(BUILD_DIR) -Wl,-rpath,/usr/lib/typevoice -Wl,-rpath,'$$ORIGIN/../engine/qwen3-asr.cpp/build'
LIBS := -lqwen3-asr -lggml -lggml-base -lpthread

TARGET := typevoice-server

all: $(TARGET)

$(TARGET): typevoice_server.cpp persona_engine.cpp persona_engine.h ../common/json_string.h
	$(CXX) $(CXXFLAGS) $(INCLUDES) typevoice_server.cpp persona_engine.cpp -o $@ $(LDFLAGS) $(LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
