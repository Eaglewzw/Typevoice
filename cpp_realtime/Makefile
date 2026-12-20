CXX := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra
PKG_CFLAGS := $(shell pkg-config --cflags libpulse-simple alsa libcurl)
PKG_LIBS := $(shell pkg-config --libs libpulse-simple alsa libcurl) -lpthread

TARGET := realtime_asr

all: $(TARGET)

$(TARGET): realtime_asr.cpp
	$(CXX) $(CXXFLAGS) $(PKG_CFLAGS) $< -o $@ $(PKG_LIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
