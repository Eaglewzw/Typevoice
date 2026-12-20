CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra
PKG_CFLAGS := $(shell pkg-config --cflags gtk+-3.0 x11 xi xtst libpulse-simple alsa libcurl)
PKG_LIBS := $(shell pkg-config --libs gtk+-3.0 x11 xi xtst libpulse-simple alsa libcurl) -lpthread

TARGET := qwen3-typeless

all: $(TARGET)

$(TARGET): qwen3_typeless.cpp
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) $< -o $@ $(PKG_LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
